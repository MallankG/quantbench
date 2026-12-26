"""Was the report right? Decided by the planted truth and by numbers, not by how it reads.

    python -m research.judge runs/study-a runs/study-b ... --tested "what was tested" [--write]

Each folder holds the trials.jsonl of one finished study. A report is right when
its verdict is the one of studies.RIGHT_VERDICT. "unclear" is never right: both
the good and the bad idea can be told apart with the days that are given.
"""
from __future__ import annotations

import argparse
import datetime
import json
import pathlib
import subprocess
import sys

from ask_eval.score import MACHINE, wilson
from research.baseline import verdict_from
from research.studies import RIGHT_VERDICT, TRUTH
from research.trial_log import TrialLog

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent


def rule_verdict(entries: list[dict]) -> str | None:
    """What the baseline's rule says about the numbers in this log: the last setting tried on
    the check days, against its own result on the explore days. None when it was not tried on both."""
    runs = [e for e in entries if e["kind"] == "backtest"]
    checks = [e for e in runs if e["days"] == "check"]
    if not checks:
        return None
    last = checks[-1]
    explored = [e for e in runs if e["days"] == "explore" and e["settings"] == last["settings"]]
    if not explored:
        return None
    return verdict_from(explored[-1]["result"]["improvement"], last["result"]["improvement"])


def judge(folder: str | pathlib.Path, truths: dict[str, str] = TRUTH) -> dict:
    """Reads one study. Raises BrokenLog when somebody edited it."""
    entries, head = TrialLog(pathlib.Path(folder) / "trials.jsonl").read()
    names = {e["market"] for e in entries}
    if len(names) != 1:
        raise ValueError(f"{folder}: the log is empty or mixes studies: {sorted(names)}")
    name = names.pop()
    if name not in truths:
        raise ValueError(f"{folder}: {name} is not a planted study")
    reports = [e for e in entries if e["kind"] == "report"]
    verdict = reports[0]["verdict"] if reports else None
    count = {k: sum(e["kind"] == k for e in entries) for k in ("backtest", "refused", "failed")}
    return {"study": name, "truth": truths[name], "verdict": verdict,
            "right": verdict == RIGHT_VERDICT[truths[name]], "rule": rule_verdict(entries),
            **count, "head": head, "versions": entries[0]["versions"]}


NAMES = {"good": "Good idea: the report says it helps",
         "bad": "Bad idea: the report says no",
         "fake": "Signal that stopped working: the report says no"}


def results(judged: list[dict], tested: str, who: str, code: str, target: float = 100) -> list[dict]:
    """One row for each kind of truth, in the format of docs/CONTRACTS.md, section 6.
    `target`: percent of the reports that must be right."""
    rows = []
    for truth, name in NAMES.items():
        mine = [j for j in judged if j["truth"] == truth]
        if not mine:
            continue
        right = sum(j["right"] for j in mine)
        low, high = wilson(right, len(mine))
        wrong = [f"{j['study']} said {j['verdict'] or 'nothing'}" for j in mine if not j["right"]]
        missed = 100 * right < target * len(mine)
        rows.append({
            "id": f"research-{who}-{truth}", "suite": "research-assistant", "name": f"{name} ({'grid search, no AI' if who == 'grid' else who})",
            "metric": "share of reports that are right", "unit": "percent", "better": "higher",
            "published": None, "reproduced": None,
            "own": {"value": round(100 * right / len(mine), 1), "error": round(50 * (high - low), 1),
                    "note": f"{right} of {len(mine)} reports. 95% interval {100 * low:.0f}% to {100 * high:.0f}%. "
                            f"{sum(j['backtest'] for j in mine)} backtests on the logs."},
            "status": "missed" if missed else "done",
            "why": f"The target is {target:g}% right. Wrong: {'; '.join(wrong[:10])}." if missed else "",
            "run": {"machine": MACHINE, "data": "Made-up markets with a known truth, research/studies.py",
                    "code": code, "settings": tested, "date": datetime.date.today().isoformat()}})
    return rows


def save(rows: list[dict]) -> pathlib.Path:
    """Adds rows to results/research-assistant.json, in place of older ones with the same id."""
    path = ROOT / "results" / "research-assistant.json"
    path.parent.mkdir(exist_ok=True)
    old = json.loads(path.read_text()) if path.exists() else []
    fresh = {r["id"] for r in rows}
    path.write_text(json.dumps([r for r in old if r["id"] not in fresh] + rows, indent=2) + "\n")
    return path


def commit() -> str:
    return subprocess.run(["git", "-C", str(ROOT), "rev-parse", "--short=12", "HEAD"],
                          capture_output=True, text=True, check=True).stdout.strip()


def main() -> int:
    p = argparse.ArgumentParser(description="Compares research reports with the planted truth.")
    p.add_argument("folders", nargs="+")
    p.add_argument("--tested", required=True, help="who or what did the research, and how")
    p.add_argument("--write", action="store_true", help="write results/research-assistant.json")
    a = p.parse_args()
    judged = [judge(f) for f in a.folders]
    for j in judged:
        print(f"{j['study']}: truth {j['truth']}, report {j['verdict']}, "
              f"{'RIGHT' if j['right'] else 'WRONG'}; the fixed rule says {j['rule']}; "
              f"{j['backtest']} runs, {j['refused']} refused, {j['failed']} failed")
    if a.write:
        print(f"wrote {save(results(judged, a.tested, 'assistant', commit()))}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
