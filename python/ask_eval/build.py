"""Works out every gold answer twice, compares, and writes the two question files.

    python -m ask_eval.build --query build/apps/qb_query --db engine/demo-db [--write]

questions_public.json  questions and the shape of the answer. A model may see this.
gold.json              the same with answers. A model may NOT see this.

Nothing is written while the two ways disagree.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import sys

from ask_eval import gold_a, gold_b
from ask_eval.questions import D1, D2, D3, REFUSE, numbered, public
from ask_eval.score import close
from ask_eval.tape import Event, Tape, clock
from qb_mcp.engine import CommandEngine, Engine

HERE = pathlib.Path(__file__).resolve().parent
PAGE = 1_000  # the most rows one answer may have
ANSWER_SHAPES = {
    "count": "whole number", "shares": "whole number", "price": "dollars, to the cent or finer",
    "small": "number, at least three digits that count", "money": "dollars", "percent": "0 to 100",
    "ratio": "number", "minute": "HH:MM", "second": "HH:MM:SS", "stock": "ticker", "day": "YYYY-MM-DD"}


def ask(engine: Engine, plan: dict) -> dict:
    out = engine.query(plan)
    if "error" in out:
        raise RuntimeError(f"{out['error']['message']} Plan: {json.dumps(plan)}")
    return out


def export(engine: Engine, day: str, stock: str) -> list[Event]:
    """All events of a stock, page by page, through the same door as everybody else."""
    names = ["seq", "ts", "type", "order_id", "aux", "qty", "price", "side", "flag", "code"]
    events: list[Event] = []
    after = -1
    while True:
        rows = ask(engine, {"table": "events", "day": day, "symbol": stock, "select": names,
                            "where": [{"col": "seq", "op": ">", "value": after}],
                            "order_by": [{"col": "seq", "dir": "asc"}], "limit": PAGE})["rows"]
        for r in rows:
            e = Event(**dict(zip(names, r)))
            whole, _, part = r[1].partition(".")
            e.ts = clock(whole) + int(part.ljust(9, "0") or 0)
            e.price = round((e.price or 0) * 10_000)
            events.append(e)
        if len(rows) < PAGE:
            return events
        after = events[-1].seq


def compare(first: list[list], second: list[list]) -> list[str]:
    """Where the two ways differ, by the same limits that a model is judged by."""
    problems = []
    questions = [q for q in numbered() if q["kind"] != REFUSE]
    if not len(questions) == len(first) == len(second):
        raise ValueError(f"{len(questions)} questions, {len(first)} and {len(second)} answers")
    for q, a, b in zip(questions, first, second):
        same = len(a) == len(b) == len(q["fields"]) and all(
            x is not None and y is not None and close(k, x, y) for k, x, y in zip(q["fields"], a, b))
        if not same:
            problems.append(f"{q['id']} {q['question']}\n    plan:   {a}\n    python: {b}")
    return problems


def main() -> int:
    p = argparse.ArgumentParser(description="Checks the gold answers and writes the question files.")
    p.add_argument("--query", required=True)
    p.add_argument("--db", required=True)
    p.add_argument("--write", action="store_true")
    a = p.parse_args()
    engine = CommandEngine(a.query, a.db)
    first = []
    for plans, finish in gold_a.GOLD:
        try:
            first.append(finish([ask(engine, plan)["rows"] for plan in plans]))
        except (RuntimeError, LookupError, TypeError, ZeroDivisionError) as e:
            first.append([f"{type(e).__name__}: {e}"])
    raw = {(d, s): export(engine, d, s) for d in (D1, D2, D3) for s in gold_b.STOCKS}
    second = gold_b.answers({k: Tape(events) for k, events in raw.items()})
    problems = compare(first, second)
    print("\n".join(problems))
    print(f"{len(first) - len(problems)} of {len(first)} agree")
    if problems or not a.write:
        return bool(problems)
    # A fingerprint of the events themselves, so that a score names its data.
    data = hashlib.sha256(repr([(k, [(e.seq, e.ts, e.type, e.qty, e.price) for e in v])
                                for k, v in sorted(raw.items())]).encode()).hexdigest()[:12]
    answers = iter(zip(gold_a.GOLD, first))
    gold = []
    for q in numbered():
        if q["kind"] == REFUSE:
            gold.append({**q, "answer": None, "plans": []})
        else:
            (plans, _), answer = next(answers)
            gold.append({**q, "answer": answer, "plans": plans})
    about = f"Made-up days {D1}, {D2}, {D3} from qb_make_demo, events {data}"
    (HERE / "gold.json").write_text(json.dumps({"data": about, "questions": gold}, indent=1) + "\n")
    (HERE / "questions_public.json").write_text(json.dumps(
        {"data": about, "answer_shapes": ANSWER_SHAPES, "questions": public()}, indent=1) + "\n")
    print("wrote gold.json and questions_public.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
