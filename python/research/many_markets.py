"""How often is the plain rule right? Many made-up markets, none of them used in the six studies.

    python -m research.many_markets --backtest engine/build/apps/qb_backtest --markets 20 [--write]

This gives two things. First, proof that the planted truths really are what we say:
the average improvement over many markets. Second, the score of the grid search
(baseline.py), so that an assistant is compared with something.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import pathlib
import tempfile

import numpy as np

from research import baseline
from research.build_studies import write
from research.engine import open_backtester
from research.judge import commit, judge, results, save
from research.lab import Lab, Market
from research.studies import NO_LINK, link_on


def one(job: tuple[str, str, str]) -> dict:
    """Makes a market, lets the grid search study it, and throws the market away."""
    name, truth, program = job
    with tempfile.TemporaryDirectory() as tmp:
        path = write(name, truth, pathlib.Path(tmp), pathlib.Path(program))
        market = Market.load(path)
        lab = Lab(market, open_backtester(market), pathlib.Path(tmp) / "run")
        grid = market.engine["baseline_grid"]
        out = baseline.study(lab, grid["setting"], grid["values"])
        verdict = judge(lab.folder, {name: truth})
    # The improvement on each check day, by the chosen setting.
    days = [(d["day"], d["improvement"]) for d in out["check"]["by_day"]]
    return {**verdict, "check_days": days}


def main() -> None:
    p = argparse.ArgumentParser(description="The grid search on many planted markets.")
    p.add_argument("--backtest", required=True)
    p.add_argument("--markets", type=int, default=20, help="markets for each truth")
    p.add_argument("--jobs", type=int, default=2)
    p.add_argument("--write", action="store_true", help="write results/research-assistant.json")
    a = p.parse_args()
    jobs = [(f"extra-{truth}-{i:02}", truth, a.backtest)
            for truth in ("good", "bad", "fake") for i in range(a.markets)]
    with concurrent.futures.ProcessPoolExecutor(a.jobs) as pool:
        judged = list(pool.map(one, jobs))
    for truth in ("good", "bad", "fake"):
        mine = [j for j in judged if j["truth"] == truth]
        daily = [gain for j in mine for _, gain in j["check_days"]]
        error = 1.96 * np.std(daily, ddof=1) / len(daily) ** 0.5
        works = link_on(truth, mine[0]["check_days"][0][0]) != NO_LINK
        print(f"{truth}: {sum(j['right'] for j in mine)} of {len(mine)} right. Improvement on a check day "
              f"{np.mean(daily):+.1f} dollars, give or take {error:.1f}. The flow "
              f"{'predicts' if works else 'does not predict'} the price there.")
    if a.write:
        tested = (f"Grid search over 3 values of one setting, then one look at the check days; "
                  f"{a.markets} markets for each truth, none of them among the six studies")
        print(f"wrote {save(results(judged, tested, 'grid', commit(), target=90))}")


if __name__ == "__main__":
    main()
