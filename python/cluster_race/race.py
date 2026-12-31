"""Measures the distributed backtests and races them against Ray. Needs root.

    python -m cluster_race.race --build engine/build --db /data/db --made-up /tmp/demo-db

One computer plays all machines: each has its own network namespace, and slow_net holds
every packet back between them. The rounds take turns, so a slow phase of a shared computer
hits all of them. No time is written unless all answers are equal to those of one machine.
"""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
STOCKS = ["BAC", "CSCO", "INTC", "KO", "PFE"]
HUNDRED = {"grid": {"strategy": ["maker", "maker_ofi"], "latency_us": [50, 100, 200, 500, 1000],
                    "params": {"half_spread": [0.005, 0.01, 0.015, 0.02, 0.03], "skew_per_100": [0.001, 0.002]}}}
TINY = {"days": ["2026-01-05"], "symbols": ["ACME"], "base": {"to": "09:59"},
        "grid": {"strategy": ["maker", "maker_ofi"], "latency_us": [50, 100, 200, 500], "params": {"half_spread": [0.005, 0.01, 0.015, 0.02, 0.03]}}}
FAST_NET, SLOW_NET = (1000, 5000), (100, 50000)  # Mbit/s, and microseconds one way
RAY_AHEAD = {FAST_NET: 2, SLOW_NET: 4}  # calls waiting at each actor. The best of 2, 3 and 4 on each network


class Machines:
    """slow_net and everything that was started on its machines. All of it ends with the block.

    Each machine has a disk folder of its own, which its programs see as /mnt."""

    def __init__(self, build: pathlib.Path, net: tuple[int, int], count: int = 5):
        self.build, self.net, self.count, self.children = build, net, count, []
        self.disks = tempfile.TemporaryDirectory(prefix="qb-race-", ignore_cleanup_errors=True)

    def __enter__(self):
        mbit, delay = self.net
        self.wire = subprocess.Popen([self.build / "bench/slow_net", "--machines", str(self.count), "--mbit", str(mbit),
                                      "--delay_us", str(delay)], stdout=subprocess.PIPE, text=True)
        if self.wire.stdout.readline() != "ready\n":
            raise RuntimeError("slow_net did not start. It needs root and /dev/net/tun")
        return self

    def start(self, machine: int, args: list, env: dict | None = None, **more) -> subprocess.Popen:
        clean = {k: v for k, v in os.environ.items() if "proxy" not in k.lower()}
        disk = pathlib.Path(self.disks.name) / str(machine)
        disk.mkdir(exist_ok=True)
        # `ip netns exec` gives each program its own list of mounts, so no other program sees this one.
        p = subprocess.Popen(["ip", "netns", "exec", f"qb{machine}", "sh", "-c", 'mount --bind "$0" /mnt && exec "$@"',
                              str(disk), *map(str, args)], start_new_session=True, env={**clean, **(env or {})}, **more)
        self.children.append(p)
        return p

    def __exit__(self, *_):
        for machine in range(self.count):  # Ray's helpers leave their group, but not their machine
            pids = subprocess.run(["ip", "netns", "pids", f"qb{machine}"], capture_output=True, text=True).stdout
            for pid in map(int, pids.split()):
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
        for p in self.children:
            p.wait()
        self.wire.send_signal(signal.SIGTERM)
        self.wire.wait()
        self.disks.cleanup()


def checked(p: subprocess.Popen, what: str) -> None:
    if p.wait():
        raise RuntimeError(f"{what} failed with {p.returncode}")


def alone(build, plan, db, threads, out) -> float:
    start = time.perf_counter()
    checked(subprocess.Popen([build / "apps/qb_sweep", "--db", db, "--plan", plan, "--threads", str(threads), "--out", out]), "qb_sweep")
    return time.perf_counter() - start


def ours(build, plan, db, workers, net, truth, freeze_after=None) -> dict:
    """Everything from the start of the programs to the finished file. Nothing is kept from before."""
    with Machines(build, net) as m:
        tmp = pathlib.Path(m.disks.name) / "0"
        start = time.perf_counter()
        boss = m.start(0, [build / "apps/qb_coordinator", "--host", "10.77.0.1", "--db", db, "--plan", plan, "--log", "/mnt/log",
                           "--out", "/mnt/out.json", "--stats", "/mnt/stats.json"], stderr=subprocess.DEVNULL)
        crew = [m.start(i, [build / "apps/qb_worker", "--at", "10.77.0.1:7070", "--name", f"w{i}", "--cache", "/mnt/cache"])
                for i in range(1, workers + 1)]
        if freeze_after:
            time.sleep(freeze_after)
            os.killpg(crew[0].pid, signal.SIGSTOP)
        checked(boss, "qb_coordinator")
        seconds = time.perf_counter() - start
        if (tmp / "out.json").read_bytes() != truth.read_bytes():
            raise RuntimeError("the answers differ from those of one machine")
        return {"seconds": seconds, **json.loads((tmp / "stats.json").read_text())}


def with_ray(build, jobs, way, workers, net, truth) -> float:
    """Only the work. Starting Ray (about 20 seconds here) is not counted."""
    ray = pathlib.Path(sys.executable).parent / "ray"
    with Machines(build, net) as m:
        quiet = {"stdout": subprocess.DEVNULL, "stderr": subprocess.DEVNULL}
        token = pathlib.Path(m.disks.name) / "token"  # Ray's machines want to know each other. One for each race, never kept
        token.touch(0o600)
        token.write_text(secrets.token_hex(32))
        common = {"RAY_AUTH_TOKEN_PATH": str(token), "RAY_ADDRESS": "10.77.0.1:6379"}
        for i in range(workers + 1):
            where = ["--head", "--port=6379", "--include-dashboard=false", "--temp-dir=/mnt/ray"] if i == 0 else ["--address=10.77.0.1:6379"]
            m.start(i, [ray, "start", "--block", "--disable-usage-stats", f"--node-ip-address=10.77.0.{i + 1}", f"--num-cpus={int(i > 0)}",
                        f"--object-store-memory={10 ** 9}", *where], common, **quiet)
            if i == 0:
                time.sleep(6)
        waiter = f"import ray,time; ray.init(address='auto',log_to_driver=False)\nwhile ray.cluster_resources().get('CPU',0)<{workers}: time.sleep(.2)"
        checked(m.start(0, [sys.executable, "-c", waiter], common, **quiet), "the start of Ray")
        out = m.start(0, [sys.executable, pathlib.Path(__file__).with_name("ray_side.py"), way, build / "apps/qb_job", jobs, workers, RAY_AHEAD[net]],
                      common, stdout=subprocess.PIPE, text=True)
        text = out.communicate()[0]
        checked(out, "ray_side.py")
    result = json.loads(text)
    right = {r["key"]: r["answer"] for r in json.loads(truth.read_text())["results"]}
    if result["answers"] != right:
        raise RuntimeError("Ray's answers differ from those of one machine")
    return result["seconds"]


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--build", type=pathlib.Path, default=ROOT / "engine/build")
    ap.add_argument("--db", type=pathlib.Path, required=True, help="database with real days, outside of the repository")
    ap.add_argument("--made-up", type=pathlib.Path, required=True, help="database of qb_make_demo")
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--parts", default="speed,small,slow,frozen,full", help="which measurements, for a quick look")
    ap.add_argument("--raw", type=pathlib.Path, default=pathlib.Path("cluster-race.json"), help="all single times; parts add to it")
    a = ap.parse_args()
    build, parts = a.build.resolve(), a.parts.split(",")
    raw = json.loads(a.raw.read_text()) if a.raw.exists() else {}
    work = pathlib.Path(tempfile.mkdtemp(prefix="qb-race-plans-"))

    def prepare(name: str, plan: dict, db: pathlib.Path) -> tuple:
        file, truth, jobs = work / f"{name}.json", work / f"{name}.truth", work / f"{name}.jobs"
        file.write_text(json.dumps(plan))
        alone(build, file, db, 4, truth)
        with jobs.open("w") as f:
            checked(subprocess.Popen([build / "apps/qb_job", "--db", db, "--jobs", file], stdout=f), "qb_job")
        return file, truth, jobs

    def rounds(part: str, ways: dict, runs: int = a.runs) -> None:
        times = raw.setdefault(part, {})
        times.update({name: [] for name in ways})
        for i in range(runs):
            order = list(ways) if i % 2 else list(ways)[::-1]
            for name in order:
                t = ways[name]()
                times[name].append(t)
                print(f"{part}, round {i + 1}, {name}: {t if isinstance(t, float) else t['seconds']:.2f} s", flush=True)
        times["load"] = os.getloadavg()[0]
        a.raw.write_text(json.dumps(raw, indent=1))

    db, demo = a.db.resolve(), a.made_up.resolve()
    if {"speed", "slow", "frozen"} & set(parts):
        plan, truth, jobs = prepare("race", {"days": ["2025-12-08"], "symbols": STOCKS, **HUNDRED}, db)
        if "speed" in parts:
            rounds("speed", {**{f"ours-{n}": lambda n=n: ours(build, plan, db, n, FAST_NET, truth) for n in (1, 2, 4)},
                             **{f"alone-{n}": lambda n=n: alone(build, plan, db, n, work / "x") for n in (1, 2, 4)},
                             **{f"ray-{w}-4": lambda w=w: with_ray(build, jobs, w, 4, FAST_NET, truth) for w in ("tasks", "actors")}})
        if "slow" in parts:
            rounds("slow", {"ours-4": lambda: ours(build, plan, db, 4, SLOW_NET, truth),
                            **{f"ray-{w}-4": lambda w=w: with_ray(build, jobs, w, 4, SLOW_NET, truth) for w in ("tasks", "actors")}}, 3)
        if "frozen" in parts:
            rounds("frozen", {"ours-4": lambda: ours(build, plan, db, 4, FAST_NET, truth, freeze_after=4)}, 3)
    if "small" in parts:
        plan2, truth2, jobs2 = prepare("small", TINY, demo)
        rounds("small", {"ours-4": lambda: ours(build, plan2, demo, 4, FAST_NET, truth2), "alone-4": lambda: alone(build, plan2, demo, 4, work / "x"),
                         **{f"ray-{w}-4": lambda w=w: with_ray(build, jobs2, w, 4, FAST_NET, truth2) for w in ("tasks", "actors")}})
    if "full" in parts:
        days = [f"2025-12-{d:02}" for d in range(8, 13)]
        file, truth3 = work / "full.json", work / "full.truth"
        file.write_text(json.dumps({"days": days, **HUNDRED}))
        rounds("full", {"ours-4": lambda: ours(build, file, db, 4, FAST_NET, truth3), "alone-4": lambda: alone(build, file, db, 4, truth3)}, 1)
    shutil.rmtree(work)


if __name__ == "__main__":
    main()
