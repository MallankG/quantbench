"""A researcher without AI: try a list of settings, keep the best, check it once.

It uses the same Lab, the same log and the same report as an AI assistant, so
the two can be compared. Its rule was fixed before any market was built:

1. Explore days: change one setting at a time, over a short list of values.
2. Take the setting with the best Sharpe ratio of the improvement.
3. Check days: run that one setting, once.
4. Verdict "helps" when the average improvement is above zero on the explore
   days AND on the check days, AND the deflated Sharpe score of the check result
   (pure luck, with as many tries, would do worse this often) is at least 95%. Otherwise "does not help".

    python -m research.baseline --market planted/study-1/market.json --folder runs/baseline-1
"""
from __future__ import annotations

import argparse
import json

from research.lab import Lab, Market

SURE = 0.95


def verdict_from(explore: dict, check: dict) -> str:
    """The rule of step 4. The judge uses it too, on the numbers in any log."""
    good = (explore["mean"] > 0 and check["mean"] > 0
            and check["chance_above_zero_after_tries"] >= SURE)
    return "helps" if good else "does_not_help"


def study(lab: Lab, name: str, values: list[float]) -> dict:
    best = None
    for v in values:
        r = lab.run_backtest({"days": "explore", name: v}, f"Grid search: {name} = {v:g} beats the default.")
        if "error" not in r and (best is None or r["improvement"]["sharpe"] > best["improvement"]["sharpe"]):
            best = r
    if best is None:
        raise RuntimeError("no run worked")
    check = lab.run_backtest({**best["settings"], "days": "check"},
                             "The best setting from the explore days still helps on later days.")
    if "error" in check:
        raise RuntimeError(check["error"]["message"])
    verdict = verdict_from(best["improvement"], check["improvement"])
    c = check["improvement"]
    text = (f"Tried {name} = {', '.join(f'{v:g}' for v in values)} on the explore days. "
            f"The best was {best['settings'][name]:g}. On the check days the improvement was "
            f"{c['mean']:.4g} dollars a minute, with a deflated Sharpe score of "
            f"{100 * c['chance_above_zero_after_tries']:.1f}%. The line set beforehand is {100 * SURE:.0f}%.")
    return {"verdict": verdict, "best": best, "check": check, "report": lab.write_report(verdict, text)}


def main() -> None:
    p = argparse.ArgumentParser(description="The plain grid-search researcher.")
    p.add_argument("--market", required=True)
    p.add_argument("--folder", required=True)
    a = p.parse_args()
    from research.engine import open_backtester
    market = Market.load(a.market)
    grid = market.engine["baseline_grid"]
    out = study(Lab(market, open_backtester(market), a.folder), grid["setting"], grid["values"])
    print(json.dumps(out, indent=1))


if __name__ == "__main__":
    main()
