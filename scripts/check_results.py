#!/usr/bin/env python3
"""Checks results/*.json against the rules in docs/CONTRACTS.md, section 6."""
import json
import math
import pathlib
import sys

SUITES = {"option-prices", "option-speed", "queue-position", "order-flow", "fi-2010", "own-days", "database",
          "compression", "market-maker", "hedging", "ask-the-tape", "research-assistant", "model-runner",
          "recorder", "backtester", "distributed"}
problems, seen, count = [], set(), 0
for path in sorted((pathlib.Path(__file__).parent.parent / "results").glob("*.json")):
    for r in json.loads(path.read_text()):
        count += 1
        where = f"{path.name}: {r.get('id')}"
        bad = lambda text: problems.append(f"{where}: {text}")
        if missing := {"id", "suite", "name", "metric", "unit", "better", "published", "reproduced", "own",
                       "status", "why", "run"} - r.keys():
            bad(f"missing {sorted(missing)}")
            continue
        if r["id"] in seen:
            bad("id used twice")
        seen.add(r["id"])
        if r["suite"] not in SUITES:
            bad(f"unknown suite {r['suite']}")
        if r["better"] not in ("lower", "higher", "match", "none"):
            bad("better must be lower, higher, match or none")
        for column in ("published", "reproduced", "own"):
            v = r[column]
            if v is None:
                continue
            if not isinstance(v.get("value"), (int, float)) or not math.isfinite(v["value"]):
                bad(f"{column}.value is not a number")
            if v.get("error") is not None and not v["error"] >= 0:
                bad(f"{column}.error is negative")
            if column == "published" and not (v.get("source") and v.get("url", "").startswith("https://")):
                bad("published needs a source and a url")
        ran = r["reproduced"] is not None or r["own"] is not None
        if r["status"] == "not_run" and (ran or not r["why"]):
            bad("not_run needs a reason and no numbers of ours")
        if r["status"] in ("done", "missed"):
            if not ran:
                bad("has no number of ours")
            if gone := {"machine", "data", "code", "settings", "date"} - {k for k, v in (r["run"] or {}).items() if v}:
                bad(f"run is missing {sorted(gone)}")
        if r["status"] == "missed" and not r["why"]:
            bad("missed needs a why")
        if r["status"] not in ("done", "missed", "not_run"):
            bad("unknown status")
print("\n".join(problems) or f"{count} results are in order")
sys.exit(bool(problems))
