"""Runs all queries on one of the other engines, in a process of its own, so
that the engines do not share threads or memory. Prints JSON.

    python -m db_race.worker duckdb|duckdb-parquet|polars THREADS RUNS FOLDER
"""
from __future__ import annotations

import json
import os
import pathlib
import sys
import time


def timed(run, runs: int) -> tuple[list[float], object]:
    """The first run warms the caches and does not count."""
    times = []
    for _ in range(runs + 1):
        start = time.perf_counter()
        answer = run()
        times.append((time.perf_counter() - start) * 1000)
    return times[1:], answer


def duck(kind: str, threads: int, runs: int, folder: pathlib.Path) -> dict:
    import duckdb
    from db_race.queries import QUERIES
    con = duckdb.connect(str(folder / "race.duckdb") if kind == "duckdb" else ":memory:",
                         config={"threads": threads, "memory_limit": "3GB", "preserve_insertion_order": False})
    do = lambda sql, *args: con.execute(sql, *args).fetchall()  # to the end, or the connection stays busy
    for table in ("events", "quotes", "trades"):
        source = f"read_parquet('{folder}/{table}.parquet')"
        if kind == "duckdb-parquet":
            do(f"CREATE VIEW {table} AS SELECT * FROM {source}")
        elif not do("SELECT 1 FROM duckdb_tables() WHERE table_name = ?", [table]):
            # DuckDB's own format, in our order. An ENUM is its type for a few names.
            names = [n for (n,) in do(f"SELECT DISTINCT symbol::VARCHAR AS n FROM {source} ORDER BY n")]
            do("SET preserve_insertion_order = true")
            listed = ", ".join(f"'{n}'" for n in names)
            do(f"CREATE TABLE {table} AS SELECT * REPLACE (symbol::VARCHAR::ENUM({listed}) AS symbol) FROM {source}")
            do("CHECKPOINT")
            do("SET preserve_insertion_order = false")
    out = {}
    for q in QUERIES:
        times, answer = timed(lambda: con.sql(q.sql).to_arrow_table(), runs)
        out[q.id] = {"ms": times, "rows": [list(r.values()) for r in answer.to_pylist()]}
    return {"version": duckdb.__version__, "queries": out}


def polar(threads: int, runs: int, folder: pathlib.Path) -> dict:
    os.environ["POLARS_MAX_THREADS"] = str(threads)  # must be set before the import
    import polars as pl
    from db_race.queries import QUERIES
    assert pl.thread_pool_size() == threads
    frames = [pl.read_parquet(folder / f"{t}.parquet").rechunk().with_columns(pl.col("symbol").set_sorted()).lazy()
              for t in ("trades", "quotes", "events")]
    out = {}
    for q in QUERIES:
        plan = q.lazy(*frames)
        # Polars has two ways to run a plan. Each query may use the faster one.
        best = None
        for engine in ("in-memory", "streaming"):
            times, answer = timed(lambda: plan.collect(engine=engine), runs)
            if best is None or sorted(times)[len(times) // 2] < sorted(best[0])[len(best[0]) // 2]:
                best = (times, answer, engine)
        out[q.id] = {"ms": best[0], "rows": [list(r) for r in best[1].rows()], "how": best[2]}
    return {"version": pl.__version__, "queries": out}


if __name__ == "__main__":
    name, threads, runs, folder = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), pathlib.Path(sys.argv[4])
    json.dump(polar(threads, runs, folder) if name == "polars" else duck(name, threads, runs, folder), sys.stdout,
              default=int)  # DuckDB adds whole numbers up in 128 bits, which arrive as Decimal
