#!/usr/bin/env python3
"""Records a run over four workers in which one is killed, for the website.

    scripts/record_cluster.py [BUILD]        writes web/src/recorded/cluster.json

Everything in it is made up: the stocks, the day and the orders. The run is real.
"""
import datetime
import json
import pathlib
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
BUILD = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else ROOT / "engine/build").resolve()
NAMES, KILLED = "ABCD", "B"
LEASE = 2000  # shorter than normal, because the whole run takes only some seconds
PLAN = {"grid": {"strategy": ["maker", "maker_ofi"], "latency_us": [50, 200, 1000],
                 "params": {"half_spread": [0.005, 0.01, 0.015, 0.02]}}}


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        app = lambda name: str(BUILD / "apps" / name)
        subprocess.run([app("qb_make_demo"), "--out", tmp / "db", "--stocks", "6", "--days", "1", "--minutes", "390"], check=True)
        (tmp / "plan.json").write_text(json.dumps(PLAN))
        common = ["--db", tmp / "db", "--plan", tmp / "plan.json"]
        subprocess.run([app("qb_sweep"), *common, "--out", tmp / "one.json"], check=True)

        boss = subprocess.Popen([app("qb_coordinator"), *common, "--log", tmp / "log", "--out", tmp / "many.json", "--story", tmp / "story",
                                 "--stats", tmp / "stats.json", "--port", "0", "--lease", str(LEASE)], stderr=subprocess.PIPE, text=True)
        port = next(line.split()[-1] for line in boss.stderr if "listening on port" in line)
        workers = {n: subprocess.Popen([app("qb_worker"), "--at", f"127.0.0.1:{port}", "--name", n, "--cache", tmp / n]) for n in NAMES}

        def status() -> dict:
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/status") as answer:
                return json.load(answer)

        while (now := status())["done"] < now["jobs"] * 0.35:
            time.sleep(0.02)
        workers[KILLED].send_signal(signal.SIGKILL)
        killed = status()["milliseconds"]
        boss.communicate()
        assert boss.returncode == 0
        assert (tmp / "one.json").read_bytes() == (tmp / "many.json").read_bytes(), "the answers differ"
        for w in workers.values():
            w.wait()

        file = json.loads((tmp / "many.json").read_text())
        steps = [json.loads(line) for line in (tmp / "story").read_text().splitlines()]
        steps = [[s["t"], s["what"], s.get("worker", ""), s.get("job", -1)] for s in steps]
        steps.append([killed, "killed", KILLED, -1])
        steps.sort(key=lambda s: s[0])  # stable: steps of the same millisecond keep their order
        stocks = list(dict.fromkeys(r["request"]["symbol"] for r in file["results"]))
        out = {"sample": False, "recorded": str(datetime.date.today()), "commit": file["version"].split("/")[0], "stocks": stocks, "settings": len(file["results"]) // len(stocks),
               "workers": list(NAMES), "lease_ms": LEASE, "one": json.loads((tmp / "one.json").read_text())["fingerprint"], "many": file["fingerprint"], "steps": steps}
        stats = json.loads((tmp / "stats.json").read_text())
        assert stats["lost_workers"] == 1 and stats["copies"] > 0, stats
    target = ROOT / "web/src/recorded/cluster.json"
    target.write_text(json.dumps(out, separators=(",", ":")) + "\n")
    print(f"{target}: {len(file['results'])} jobs, {steps[-1][0] / 1000:.1f} seconds, {killed / 1000:.1f} s until the kill")


if __name__ == "__main__":
    main()
