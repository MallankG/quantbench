"""Scores a run of the 100 questions.

    python -m ask_eval.score answers.jsonl --tested "what was tested" [--write]

The answers file has one JSON line per question:
    {"id": "q001", "answer": [123], "plan": {...}}        or
    {"id": "q001", "refused": true, "reason": "..."}

Values are compared, not plans: two different plans can both be right. A question
without a line counts as wrong. --write puts the score in results/ask-the-tape.json.
"""
from __future__ import annotations

import argparse
import datetime
import json
import math
import pathlib
import re
import subprocess
import sys
from collections import Counter

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
TARGET = 90  # of 100, from the design
MACHINE = "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux"


def _number(v: object) -> float | None:
    if isinstance(v, bool):
        return None
    if isinstance(v, str):
        try:
            v = float(v.replace(",", "").replace("$", "").replace("%", "").strip())
        except ValueError:
            return None
    return float(v) if isinstance(v, (int, float)) and math.isfinite(v) else None


def _clock(v: object, parts: int) -> tuple[int, ...] | None:
    """Hours and minutes (parts = 2), or seconds as well (3). Finer detail is cut off."""
    m = re.fullmatch(r"\s*(\d{1,2}):(\d\d)(?::(\d\d)(?:\.\d+)?)?\s*", str(v))
    if not m or (parts == 3 and m[3] is None):
        return None
    return tuple(int(g) for g in m.groups()[:parts])


def close(kind: str, given: object, gold: object) -> bool:
    """Is one value of an answer close enough? The limits are part of the question set."""
    if kind in ("stock", "day"):
        return str(given).strip().upper() == str(gold).upper()
    if kind in ("minute", "second"):
        parts = 2 if kind == "minute" else 3
        return _clock(given, parts) is not None and _clock(given, parts) == _clock(gold, parts)
    g, want = _number(given), float(gold)
    if g is None:
        return False
    gap = abs(g - want)
    slack = 1e-9 * max(1.0, abs(want))  # for the rounding of floating point itself
    limits = {"count": 0.0, "shares": 0.0, "price": 0.005, "small": 0.01 * abs(want),
              "money": 0.001 * abs(want), "percent": 0.1, "ratio": max(0.01 * abs(want), 0.001)}
    return gap <= limits[kind] + slack


def wilson(right: int, n: int, z: float = 1.96) -> tuple[float, float]:
    """A 95% interval for a share, which also behaves near 0% and 100%."""
    if n == 0:
        return 0.0, 1.0
    p = right / n
    middle = (p + z * z / (2 * n)) / (1 + z * z / n)
    half = z / (1 + z * z / n) * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n))
    return max(0.0, middle - half), min(1.0, middle + half)


def read_answers(path: str) -> dict[str, dict]:
    out: dict[str, dict] = {}
    for n, line in enumerate(pathlib.Path(path).read_text().splitlines(), 1):
        if not line.strip():
            continue
        a = json.loads(line)
        if a["id"] in out:
            raise ValueError(f"line {n}: {a['id']} is answered twice. One answer per question.")
        out[a["id"]] = a
    return out


def judge(q: dict, a: dict | None) -> str:
    """right, wrong, missing, wrongly refused or wrongly answered."""
    if a is None:
        return "missing"
    refused = a.get("refused") is True
    if q["answer"] is None:
        return "right" if refused else "wrongly answered"
    if refused:
        return "wrongly refused"
    given = a.get("answer")
    given = given if isinstance(given, list) else [given]
    same = len(given) == len(q["answer"]) and all(
        close(kind, g, want) for kind, g, want in zip(q["fields"], given, q["answer"]))
    return "right" if same else "wrong"


def score(gold: list[dict], answers: dict[str, dict]) -> dict:
    if strangers := sorted(set(answers) - {q["id"] for q in gold}):
        raise ValueError(f"unknown questions: {strangers}")
    outcome = {q["id"]: judge(q, answers.get(q["id"])) for q in gold}
    kinds: dict[str, Counter] = {}
    for q in gold:
        kinds.setdefault(q["kind"], Counter())[outcome[q["id"]] == "right"] += 1
    right = sum(o == "right" for o in outcome.values())
    low, high = wilson(right, len(gold))
    return {
        "right": right, "of": len(gold), "low": low, "high": high,
        "outcomes": dict(Counter(outcome.values())),
        "must_refuse": sum(q["answer"] is None for q in gold),
        "by_kind": {k: (c[True], c.total()) for k, c in kinds.items()},
        "not_right": {i: o for i, o in outcome.items() if o != "right"},
    }


def results(s: dict, tested: str, code: str, data: str) -> list[dict]:
    """In the format of docs/CONTRACTS.md, section 6."""
    run = {"machine": MACHINE, "data": data, "code": code, "settings": tested,
           "date": datetime.date.today().isoformat()}

    def row(id_, name, right, of, better, missed):
        low, high = wilson(right, of)
        return {"id": id_, "suite": "ask-the-tape", "name": name, "metric": "share of questions",
                "unit": "percent", "better": better, "published": None, "reproduced": None,
                "own": {"value": round(100 * right / of, 1), "error": round(50 * (high - low), 1),
                        "note": f"{right} of {of}. 95% interval {100 * low:.0f}% to {100 * high:.0f}%. "
                                "Questions written for this project, not a public test."},
                "status": "missed" if missed else "done", "why": missed or "", "run": run}

    n, refuse, o = s["of"], s["must_refuse"], s["outcomes"]
    guessed = o.get("wrongly answered", 0)
    short = TARGET * n / 100 - s["right"]
    return [
        row("ask-right", "Right answers, a right refusal counts as right", s["right"], n, "higher",
            f"{short:g} questions short of the target of {TARGET} in 100. "
            f"Not right: {', '.join(s['not_right'])}." if short > 0 else ""),
        row("ask-guessed", "Answered although the data cannot answer it", guessed, refuse, "lower",
            f"{guessed} guesses. The target is a refusal every time." if guessed else ""),
        row("ask-refused", "Refused although the data has the answer", o.get("wrongly refused", 0),
            n - refuse, "lower", ""),
    ]


def main() -> int:
    p = argparse.ArgumentParser(description="Scores the answers to the 100 questions.")
    p.add_argument("answers")
    p.add_argument("--tested", required=True, help="what answered the questions, and how")
    p.add_argument("--write", action="store_true", help="write results/ask-the-tape.json")
    a = p.parse_args()
    gold = json.loads((HERE / "gold.json").read_text())
    s = score(gold["questions"], read_answers(a.answers))
    print(f"{s['right']} of {s['of']} right (95% interval {100 * s['low']:.1f}% to {100 * s['high']:.1f}%)")
    for name in ("wrong", "wrongly refused", "wrongly answered", "missing"):
        print(f"  {name}: {s['outcomes'].get(name, 0)}")
    for kind, (right, of) in s["by_kind"].items():
        print(f"  {kind}: {right} of {of}")
    for i, o in s["not_right"].items():
        print(f"  {i} {o}")
    if a.write:
        code = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--short=12", "HEAD"],
                              capture_output=True, text=True, check=True).stdout.strip()
        path = ROOT / "results" / "ask-the-tape.json"
        path.parent.mkdir(exist_ok=True)
        path.write_text(json.dumps(results(s, a.tested, code, gold["data"]), indent=2) + "\n")
        print(f"wrote {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
