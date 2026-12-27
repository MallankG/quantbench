#!/usr/bin/env python3
"""Writes the result tables of README.md and docs/INTERVIEW.md from results/*.json.

    python3 scripts/results_table.py           writes them
    python3 scripts/results_table.py --check   changes nothing, exit code 1 if a table is old

A table stands between two marker lines. Rounding never helps us: "lower is better"
is rounded up, "higher is better" down, and the other way round for a tool we compare
with. A number that should match a published one is rounded away from it, and an error
bar is always rounded up.
"""
import argparse
import decimal
import json
import pathlib
import re
import sys
from decimal import Decimal

ROOT = pathlib.Path(__file__).resolve().parent.parent
BEGIN, END = "<!-- results: begin (scripts/results_table.py) -->", "<!-- results: end -->"
COLUMNS = ("published", "reproduced", "own")

# (id, plain name). An id that ends in * stands for all rows that begin like that. The
# tests of a language model have no rows until somebody runs one. Until then they stand
# in the table as "not run", and afterwards their scores appear by themselves.
README = [
    ("benchop-call-price-100", "European call, stock 100, all digits (BENCHOP)"),
    ("ls-grid-36-20-1", "American put, stock 36, grid"),
    ("closest-lsm-put", "American put by simulation: closest relative error, goal 0.0001"),
    ("maker-paper-t1-inventory-profit", "Market maker of Avellaneda and Stoikov, profit in their simulation"),
    ("maker-real-maker-queue-after", "Plain market maker on real days, profit after costs, per stock and day"),
    ("hedge-four-times-the-trades", "Four times the hedge trades: error falls by, simulated prices"),
    ("hedge-real-four-times-the-trades", "The same on real prices"),
    ("queue-front-minus-back-all", "Front of the queue minus back, five stocks, in ticks (cents)"),
    ("ofi-1m-best-out", "Order flow explains the same minute, unseen half hour (R-squared)"),
    ("ofi-next-minute", "Order flow predicts the next minute, seven lags (R-squared)"),
    ("ofi-next-minute-one-lag", "The same with one lag"),
    ("fi2010-mlplob-10", "MLPLOB on FI-2010, 10 events ahead (F1)"),
    ("fi2010-deeplob-average", "DeepLOB on FI-2010, average of five distances (F1)"),
    ("own-days-verdict", "Network against straight line on two unseen days"),
    ("size-events", "One market event in the database, 80 bytes unpacked"),
    ("q11-quantbench-4t", "Messages by type, 38 million rows, 4 threads: QuantBench"),
    ("q11-duckdb-4t", "The same question: DuckDB"),
    ("model-runner-same-decision", "C++ and PyTorch decide the same, 10,000 windows"),
    ("recorder-lost", "Logged messages lost in 1,000 kills of the recorder"),
    ("ask-*", "Ask the tape, 100 questions to a language model"),
    ("research-*", "Research assistant, a language model on planted markets"),
]
INTERVIEW = [
    ("engine-fast-1t", "VWAP and volume per minute of one stock's day, our engine"),
    ("engine-simple-1t", "The same, simple row-by-row version"),
    ("engine-steal-4t", "Uneven work, 4 threads, work stealing"),
    ("engine-even-4t", "Uneven work, 4 threads, split evenly"),
    ("q05-quantbench-1t", "Trades joined with their quotes, QuantBench"),
    ("q05-duckdb-1t", "The same, DuckDB"),
    ("q05-polars-1t", "The same, Polars"),
    ("q11-quantbench-1t", "Messages by type, QuantBench"),
    ("q11-duckdb-1t", "The same, DuckDB"),
    ("job-all-ours-bits", "Six columns from disk, our codecs, size of a value"),
    ("job-all-simdfastpfor-bits", "The same, FastPFor library"),
    ("job-all-ours-unpack", "Six columns to 64 bits, our codecs, speed"),
    ("job-all-simdfastpfor-unpack", "The same, FastPFor library"),
    ("backtest-maker", "Backtest of the plain maker, time per market event"),
    ("backtest-threads-1", "16 backtests on 1 thread"),
    ("backtest-threads-4", "16 backtests on 4 threads"),
    ("time-to-goal-tree-lr-put", "American put within 0.01%, Leisen-Reimer tree"),
    ("time-to-goal-grid-put", "The same, finite differences"),
    ("batch-price-simd", "Option formula for a list, AVX2, one thread"),
    ("model-runner-small-cpp-avx-512-p50", "Small model, C++, median"),
    ("model-runner-small-pytorch-compiled-p50", "Small model, compiled PyTorch, median"),
    ("model-runner-paper-cpp-avx2-p50", "Model of the paper's size, C++ with AVX2, median"),
    ("model-runner-paper-pytorch-compiled-p50", "The same, compiled PyTorch"),
    ("recorder-throughput", "Recorder, fastest rate without falling behind"),
]
WAITING = {"id": "", "published": None, "reproduced": None, "own": None, "unit": "", "better": "none", "run": None,
           "status": "not_run", "why": "No language model has taken this test yet."}
TABLES = {"README.md": README, "docs/INTERVIEW.md": INTERVIEW}
NO_AI = "research-grid-"  # a plain grid search, there only to compare a model with
OTHERS = re.compile("duckdb|polars|pytorch|fastpfor|simple")  # what we compare with
DIGITS = {"benchop-call-price-100": 16}  # here the point is that nearly all digits agree
SHORT = {"percent": "%", "dollars": " dollars", "times": " times", "microseconds": " µs",
         "bytes per event": " bytes", "bits per value": " bits", "of 12,424": " of 12,424"}


def exact(x) -> Decimal:
    return Decimal(repr(x))


def digits_after_point(x: Decimal, figures: int) -> int:
    """How many places after the point keep this many figures that matter."""
    return figures - 1 - x.adjusted() if x else 0


def number(value, places: int, rounding: str) -> str:
    x = exact(value)
    if x == x.to_integral_value():
        return f"{int(x):,}"
    with decimal.localcontext() as c:
        c.prec = 40
        x = x.quantize(Decimal(1).scaleb(-max(places, 0)), rounding=rounding)
    return f"{x:,f}"


def cell(row: dict, column: str) -> str:
    v = row[column]
    if v is None:
        return "-"
    unit = SHORT.get(row["unit"], " " + row["unit"])
    if row["unit"] == "yes or no":
        return "the network wins" if v["value"] == 1 else "the network does not win"
    few = re.match(r"\d[\d,]* of \d[\d,]*\b", v.get("note") or "")
    if row["unit"] == "percent" and few:  # "2 of 2" says more than "100%"
        return few[0]
    if column == "published":  # as printed in the source
        sign, unit_text = f"{exact(v['value']):,f}", unit
        error = f" ± {exact(v['error']):f}" if v.get("error") else ""
        return sign + error + unit_text
    if row["better"] in ("lower", "higher"):
        up = (row["better"] == "lower") != bool(OTHERS.search(row["id"]))
        rounding = decimal.ROUND_CEILING if up else decimal.ROUND_FLOOR
    elif row["better"] == "match" and row["published"]:
        above = exact(v["value"]) >= exact(row["published"]["value"])
        rounding = decimal.ROUND_CEILING if above else decimal.ROUND_FLOOR
    else:
        rounding = decimal.ROUND_DOWN  # it only describes: towards zero, never a bigger effect
    if v.get("error"):
        places = max(digits_after_point(exact(v["error"]), 2), 0)
        return f"{number(v['value'], places, rounding)} ± {number(v['error'], places, decimal.ROUND_CEILING)}{unit}"
    figures = DIGITS.get(row["id"], 6 if row["better"] == "match" else 4)
    return number(v["value"], digits_after_point(exact(v["value"]), figures), rounding) + unit


def busy(row: dict) -> bool:
    """Did the script note that other programs were using the machine?"""
    run = row["run"] or {}
    load = re.search(r"load [^;]*: ([\d.]+)", run.get("settings", ""))
    return bool(load and float(load[1]) > 1.5 and re.search("second|ns", row["unit"]))


def outcome(row: dict) -> str:
    if row["status"] != "done":
        return "**missed**" if row["status"] == "missed" else "not run"
    if row["reproduced"] and row["published"]:
        return "within tolerance"
    if row["own"] and row["published"]:
        return "same method, other data"
    return "measured"


def pick(rows: dict, wanted: list) -> list:
    out = []
    for id_, name in wanted:
        if id_.endswith("*"):
            found = [r for r in rows.values() if r["id"].startswith(id_[:-1]) and not r["id"].startswith(NO_AI)]
            out += [(r, f"{name}: {r['name'][0].lower()}{r['name'][1:]}") for r in found] or [(WAITING, name)]
        elif id_ in rows:
            out.append((rows[id_], name))
    return out


def table(rows: dict, wanted: list) -> str:
    chosen = pick(rows, wanted)
    lines = [BEGIN, "", "| Test | Published | Reproduced | Own data | Result |", "|---|---|---|---|---|"]
    for r, name in chosen:
        mark = " (*)" if busy(r) else ""
        lines.append(f"| {name} | {' | '.join(cell(r, c) for c in COLUMNS)} | {outcome(r)}{mark} |")
    lines.append("")
    if any(busy(r) for r, _ in chosen):
        lines += ["(*) Other programs were using the machine during this run, so the time is only a first look.", ""]
    reasons = [f"- **{title}: {name}.** {r['why']}" for status, title in (("missed", "Missed"), ("not_run", "Not run"))
               for r, name in chosen if r["status"] == status]
    if reasons:
        lines += [*reasons, ""]
    return "\n".join([*lines, END])


def main() -> int:
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--check", action="store_true", help="only compare, for CI")
    check = p.parse_args().check
    rows = {r["id"]: r for path in sorted((ROOT / "results").glob("*.json")) for r in json.loads(path.read_text())}
    old = []
    for name, wanted in TABLES.items():
        path = ROOT / name
        text = path.read_text()
        if text.count(BEGIN) != 1 or text.count(END) != 1 or text.index(BEGIN) > text.index(END):
            print(f"{name}: needs the two marker lines, once each", file=sys.stderr)
            return 2
        fresh = text[:text.index(BEGIN)] + table(rows, wanted) + text[text.index(END) + len(END):]
        if fresh == text:
            print(f"{name}: up to date")
        elif check:
            old.append(name)
        else:
            path.write_text(fresh)
            print(f"{name}: written")
    if old:
        print(f"Old table in {', '.join(old)}: run python3 scripts/results_table.py and commit it.", file=sys.stderr)
    return int(bool(old))


if __name__ == "__main__":
    sys.exit(main())
