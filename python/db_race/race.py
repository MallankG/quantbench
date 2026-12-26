"""Runs the race and writes results/database.json and results/curves/database-race.json.

    python -m db_race.race --build engine/build --db /data/db --day 2025-12-08

No time is written unless all engines gave the same answer to every question.
"""
from __future__ import annotations

import argparse
import datetime
import json
import math
import os
import pathlib
import statistics
import subprocess
import sys

from db_race.data import ROW_GROUP, export
from db_race.queries import QUERIES, SECOND

ROOT = pathlib.Path(__file__).resolve().parents[2]
MACHINE = "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux"
NAMES = {"quantbench": "QuantBench", "duckdb": "DuckDB, own tables", "duckdb-parquet": "DuckDB, Parquet files", "polars": "Polars, in memory"}
THREADS = (1, 4)
MOST_ROWS = 10_000_000
TYPES = {name: i for i, name in enumerate(["", "add", "execute", "execute_at", "cancel", "delete", "replace", "hidden",
                                           "cross", "action", "system"])}


def ns(text: str) -> int:
    clock, _, part = text.partition(".")
    h, m, s = (int(x) for x in clock.split(":"))
    return ((h * 60 + m) * 60 + s) * SECOND + int((part or "0").ljust(9, "0"))


def ours(program: str, db: str, day: str, threads: int, runs: int) -> dict:
    out = {}
    for q in QUERIES:
        plan = {**q.plan, "day": day, "limit": MOST_ROWS}
        p = subprocess.run([program, "--db", db, "--plan", "-", "--threads", str(threads), "--max-rows", str(MOST_ROWS),
                            "--repeat", str(runs + 1)], input=json.dumps(plan), capture_output=True, text=True)
        answer = json.loads(p.stdout)
        if "error" in answer:
            raise RuntimeError(f"{q.id}: {answer['error']['message']}")
        kinds = [c["type"] for c in answer["columns"]]
        rows = [[ns(v) if kind == "time" else TYPES[v] if c["name"] == "type" else v
                 for v, kind, c in zip(row, kinds, answer["columns"])] for row in answer["rows"]]
        out[q.id] = {"ms": [t / 1000 for t in answer["stats"]["all_micros"][1:]], "rows": rows}
    return {"version": "", "queries": out}


def others(engine: str, threads: int, runs: int, folder: pathlib.Path) -> dict:
    p = subprocess.run([sys.executable, "-m", "db_race.worker", engine, str(threads), str(runs), str(folder)],
                       capture_output=True, text=True, env={**os.environ, "PYTHONPATH": str(ROOT / "python")})
    if p.returncode:
        raise RuntimeError(f"{engine} failed: {p.stderr[-2000:]}")
    return json.loads(p.stdout)


def difference(a: list, b: list) -> str | None:
    """None when two answers are equal: whole numbers and names exactly, fractions to 9 digits."""
    if len(a) != len(b):
        return f"{len(a)} rows against {len(b)}"
    for i, (x, y) in enumerate(zip(a, b)):
        same = len(x) == len(y) and all(
            u == v or (isinstance(u, (int, float)) and isinstance(v, (int, float)) and (isinstance(u, float) or isinstance(v, float))
                       and math.isclose(u, v, rel_tol=1e-9, abs_tol=1e-12)) for u, v in zip(x, y))
        if not same:
            return f"row {i}: {x} against {y}"
    return None


def result(id_: str, name: str, value: float, run: dict, unit: str = "ms") -> dict:
    return {"id": id_, "suite": "database", "name": name, "metric": "time", "unit": unit, "better": "lower", "published": None,
            "reproduced": None, "own": {"value": round(value, 4), "error": None}, "status": "done", "why": "", "run": run}


def main() -> int:
    p = argparse.ArgumentParser(description="The same questions on QuantBench, DuckDB and Polars.")
    p.add_argument("--build", default=str(ROOT / "engine/build"), help="folder of the C++ build")
    p.add_argument("--db", required=True)
    p.add_argument("--day", default="2025-12-08")
    p.add_argument("--work", default="/tmp/query/race", help="copies for the other engines; delete it afterwards")
    p.add_argument("--runs", type=int, default=9, help="timed runs of each query, after one that does not count")
    p.add_argument("--results", default=str(ROOT / "results"))
    a = p.parse_args()
    programs, folder = pathlib.Path(a.build) / "apps", pathlib.Path(a.work) / a.day
    schema = json.loads(subprocess.run([programs / "qb_query", "--db", a.db, "--schema"], check=True, capture_output=True).stdout)
    symbols = schema["symbols"]
    counts = export(str(programs / "qb_export"), a.db, a.day, symbols, folder)
    print(f"{a.day}, {len(symbols)} stocks: " + ", ".join(f"{n:,} {t}" for t, n in counts.items()))

    answers: dict[tuple[str, int], dict] = {}
    for threads in THREADS:
        for engine in NAMES:
            answers[engine, threads] = (ours(str(programs / "qb_query"), a.db, a.day, threads, a.runs) if engine == "quantbench"
                                        else others(engine, threads, a.runs, folder))
    wrong = [f"{q.id} {engine}, {threads} threads: {d}" for q in QUERIES for (engine, threads), got in answers.items()
             if (d := difference(answers["quantbench", 1]["queries"][q.id]["rows"], got["queries"][q.id]["rows"]))]
    if wrong:
        print("The answers differ, so no time counts:\n" + "\n".join(wrong))
        return 1
    print("All answers are equal.")

    commit = subprocess.run(["git", "rev-parse", "--short=12", "HEAD"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    data = (f"Nasdaq ITCH {a.day}, {len(symbols)} stocks: {counts['events']:,} events, {counts['quotes']:,} quotes, "
            f"{counts['trades']:,} trades")
    base = {"machine": MACHINE, "data": data, "code": commit, "date": datetime.date.today().isoformat()}
    settings = {"quantbench": "compressed files read through the page cache, blocks of 65,536 rows",
                "duckdb": "DuckDB {v}, its own table format, symbol as ENUM, sorted by stock and seq, memory_limit 3GB, preserve_insertion_order off",
                "duckdb-parquet": f"DuckDB {{v}}, Parquet with zstd, {ROW_GROUP:,} rows per group, same order",
                "polars": "Polars {v}, table already in memory, lazy plan, the faster of its in-memory and streaming engines"}
    results, tidy = [], []
    print(f"\n{'median ms':42}" + "".join(f"{engine + ' ' + str(t) + 't':>20}" for engine in NAMES for t in THREADS))
    for q in QUERIES:
        line = f"{q.id} {q.title:38}"[:42]
        for engine, name in NAMES.items():
            for threads in THREADS:
                got = answers[engine, threads]
                ms = statistics.median(got["queries"][q.id]["ms"])
                how = f"{settings[engine].format(v=got['version'])}. {threads} thread{'s' * (threads > 1)}, warm, median of {a.runs} runs. Follows: {q.follows}"
                results.append(result(f"{q.id}-{engine}-{threads}t", f"{q.title}: {name}, {threads} thread{'s' * (threads > 1)}", ms, {**base, "settings": how}))
                tidy.append({"query": q.id, "title": q.title, "engine": name, "threads": threads, "ms": round(ms, 4)})
                line += f"{ms:20.3f}"
        print(line)
    for t in THREADS:
        for engine in list(NAMES)[1:]:
            ratios = [statistics.median(answers[engine, t]["queries"][q.id]["ms"]) / statistics.median(answers["quantbench", t]["queries"][q.id]["ms"])
                      for q in QUERIES]
            print(f"{NAMES[engine]}, {t} threads: {math.exp(statistics.fmean(map(math.log, ratios))):.2f} times our time "
                  f"(geometric mean); faster than us on {sum(r < 1 for r in ratios)} of {len(QUERIES)}")

    inside = json.loads(subprocess.run([pathlib.Path(a.build) / "bench/bench_query", "--db", a.db, "--day", a.day],
                                       check=True, capture_output=True).stdout)
    for one in inside:
        print(f"{one['name']}: {one['value']:.4g} {one['unit']}")
        results.append(result(one["id"], one["name"], one["value"], {**base, "settings": one["settings"]}, one["unit"]))
    results.append({**result("nyse-taq-sample", "KX's queries on NYSE's free sample day", 0, {}), "own": None, "run": None, "status": "not_run",
                    "why": "NYSE's file server (ftp.nyse.com) cannot be reached from the machine that runs the tests, so the race uses a Nasdaq day."})
    out = pathlib.Path(a.results)
    (out / "curves").mkdir(parents=True, exist_ok=True)
    (out / "database.json").write_text(json.dumps(results, indent=1) + "\n")
    (out / "curves/database-race.json").write_text(json.dumps(tidy, indent=1) + "\n")
    print(f"wrote {len(results)} results")
    return 0


if __name__ == "__main__":
    sys.exit(main())
