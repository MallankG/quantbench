"""Writes results/distributed.json and its curve from the times of race.py and the sums of
bench_cluster_chaos.

    python -m cluster_race.report race.json chaos.json
"""
import datetime
import json
import math
import pathlib
import statistics
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
MACHINE = "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux"
# Half of a 95% interval is this many standard errors, for each number of runs.
T95 = {2: 12.71, 3: 4.31, 4: 3.19, 5: 2.78, 6: 2.58, 7: 2.45, 8: 2.37, 9: 2.31, 10: 2.27}
REAL = "Nasdaq ITCH 2025-12-08, stocks BAC, CSCO, INTC, KO, PFE"
FAST, SLOW = "1,000 Mbit/s and 5 ms each way", "100 Mbit/s and 50 ms each way"
ONE_COMPUTER = "All programs ran on one computer, each worker in its own network with one thread. "


def spread(xs: list[float]) -> float | None:
    return T95[len(xs)] * statistics.stdev(xs) / math.sqrt(len(xs)) if len(xs) > 1 else None


def seconds(runs: list) -> list[float]:
    return [r if isinstance(r, float) else r["seconds"] for r in runs]


def main() -> None:
    raw, chaos = (json.loads(pathlib.Path(p).read_text()) for p in sys.argv[1:3])
    code = subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=ROOT, capture_output=True, text=True, check=True).stdout.strip()
    rows = []

    def row(id_, name, metric, unit, better, value, error, note, data, settings, status="done", why=""):
        rows.append({"id": id_, "suite": "distributed", "name": name, "metric": metric, "unit": unit, "better": better,
                     "published": None, "reproduced": None,
                     "own": None if value is None else {"value": value, "error": error, "note": note}, "status": status, "why": why,
                     "run": None if value is None else {"machine": MACHINE, "data": data, "code": code, "settings": settings,
                                                        "date": str(datetime.date.today())}})

    def time_row(id_, name, part, way, note, data, settings):
        t = seconds(raw[part][way])
        half = spread(t)
        row(id_, name, "time", "seconds", "lower", round(statistics.mean(t), 2), half and round(half, 2), note, data,
            f"{settings}; mean of {len(t)} runs" if len(t) > 1 else f"{settings}; one run")

    good, rounds = chaos["good"], chaos["rounds"]
    bad = rounds - good
    row("distributed-chaos", "Runs with random failures that end with exactly the answers of one machine", "runs", f"of {rounds}", "higher",
        good, None, f"{chaos['worker_kills']:,} workers killed, {chaos['worker_freezes']:,} frozen, {chaos['slow_workers']:,} slowed down; "
        f"the coordinator killed {chaos['coordinator_kills']:,} times and frozen {chaos['coordinator_freezes']:,} times. "
        "The final file must have the same bytes, each job must be in the log once, and nothing stored may be lost.",
        "Made-up days", f"{chaos['jobs']} jobs a run, 4 workers, a lease of 0.4 seconds", status="missed" if bad else "done",
        why=f"{bad} of {rounds} runs broke a rule: {'; '.join(chaos['bad'])}" if bad else "")

    speed, jobs = raw["speed"], "500 jobs: 100 settings on 5 stocks"
    ones = seconds(speed["alone-1"])
    faster = {}
    for way, name in (("ours", "workers"), ("alone", "threads in one program")):
        for n in (1, 2, 4):
            if way == "alone" and n == 1:
                continue
            ratios = [a / b for a, b in zip(ones, seconds(speed[f"{way}-{n}"]))]  # runs of the same round
            faster[way, n] = statistics.mean(ratios), spread(ratios)
            label = f"{n} {name}" if n > 1 else "1 worker"
            row(f"distributed-speedup-{way}-{n}", f"How many times faster than one thread of one program: {label}", "speed-up", "times",
                "higher" if way == "ours" else "none", round(faster[way, n][0], 3), round(faster[way, n][1], 3),
                (ONE_COMPUTER if way == "ours" else "No coordinator and no network: what this computer can give at all. ")
                + f"One thread needs {statistics.mean(ones):.1f} seconds.", REAL,
                f"{jobs}; network of {FAST}; {len(ratios)} runs in turns" if way == "ours" else f"{jobs}; {len(ratios)} runs in turns")
    for part, net, data, what, words in (("speed", FAST, REAL, jobs, "500 jobs"), ("slow", SLOW, REAL, jobs, "500 jobs, slow network"),
                                         ("small", FAST, "One made-up day of one stock", "40 jobs of a few milliseconds", "40 tiny jobs")):
        for way, name in (("ours-4", "QuantBench"), ("ray-tasks-4", "Ray, plain tasks"), ("ray-actors-4", "Ray, actors that keep their data")):
            note = ("From the start of the programs to the finished file, data included." if way == "ours-4" else
                    "From reading the data to the last answer. Starting Ray is not counted, which helps Ray.")
            time_row(f"distributed-{part}-{way[:-2]}", f"{words}, 4 workers: {name}", part, way, note, data,
                     f"{what}; network of {net}" + ("; Ray 2.61.0, the same C++ program for each job" if "ray" in way else ""))
    time_row("distributed-small-alone", "40 tiny jobs on one machine with 4 threads", "small", "alone-4", "No coordinator and no network.",
             "One made-up day of one stock", "40 jobs of a few milliseconds")
    time_row("distributed-frozen", "500 jobs, 4 workers, one is frozen after 4 seconds and never wakes up", "frozen", "ours-4",
             "Its jobs go to others when nothing else is left, or when its lease of 5 seconds ends.", REAL, f"{jobs}; network of {FAST}")
    full = "10,000 jobs: 100 settings, 20 stocks, 5 days"
    five = "Nasdaq ITCH, 8 to 12 December 2025, 20 stocks"
    ours = raw["full"]["ours-4"][0]
    time_row("distributed-full-alone", "100 settings over five days: one machine, 4 threads", "full", "alone-4", "No coordinator and no network. Loads one stock and day at a time, with one thread, and the other threads wait for that.", five, full)
    time_row("distributed-full-ours", "100 settings over five days: 4 workers with one thread each", "full", "ours-4",
             f"{ONE_COMPUTER}So this shows what the sharing out costs, not what more machines bring. Faster than one program only "
             "because the workers load their data side by side. "
             f"{ours['bytes_sent'] / 1e9:.1f} GB of data were sent.", five, f"{full}; network of {FAST}")
    row("distributed-three-machines", "100 settings over five days: three real machines with 4 threads each", "time", "seconds", "lower", None, None, "",
        "", "", status="not_run", why="No machines were rented. The estimate was about 5 minutes. From the times measured here it would be 6 to 7.")

    (ROOT / "results/distributed.json").write_text(json.dumps(rows, indent=2) + "\n")
    curve = {"id": "distributed-speedup", "suite": "distributed", "title": "How much faster with more workers, all on one computer with 4 CPUs",
             "x": {"label": "Workers, or threads in one program", "unit": "", "log": False},
             "y": {"label": "Times faster than one thread", "unit": "times", "log": False},
             "series": [{"name": "Workers over a slow network", "points": [[n, *(round(x, 3) for x in faster["ours", n])] for n in (1, 2, 4)]},
                        {"name": "Threads in one program", "points": [[1, 1], *([n, *(round(x, 3) for x in faster["alone", n])] for n in (2, 4))]},
                        {"name": "Perfect", "points": [[1, 1], [2, 2], [4, 4]]}],
             "note": "The four virtual CPUs share real ones, so even threads without a network stay below four times."}
    (ROOT / "results/curves/distributed-speedup.json").write_text(json.dumps(curve, indent=2) + "\n")
    print(f"{len(rows)} results written")


if __name__ == "__main__":
    main()
