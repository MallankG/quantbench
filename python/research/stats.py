"""How sure can we be that a backtest is not luck?

Sharpe ratio: the average result divided by how much results swing. Everything
here is per interval (per minute, say), never scaled up to a year: a few made-up
hours scaled up to a year would look far more certain than they are.

The formulas are from Bailey and Lopez de Prado, "The Deflated Sharpe Ratio"
(2014), https://papers.ssrn.com/abstract=2460551.
"""
from __future__ import annotations

import math
from collections.abc import Sequence

import numpy as np
from scipy.stats import norm

EULER_GAMMA = 0.5772156649015329


def sharpe(x: Sequence[float]) -> float:
    """Average divided by standard deviation. 0 when the results never vary."""
    a = np.asarray(x, dtype=float)
    if a.size < 2:
        return 0.0
    sd = a.std(ddof=1)
    # A constant series has no swing to compare with. Rounding can leave a tiny one.
    return float(a.mean() / sd) if sd > 1e-12 * max(1.0, abs(a.mean())) else 0.0


def shape(x: Sequence[float]) -> tuple[float, float]:
    """Skewness (is one tail longer?) and kurtosis (how fat are the tails? 3 = normal)."""
    a = np.asarray(x, dtype=float)
    d = a - a.mean() if a.size else a
    var = float((d**2).mean()) if a.size else 0.0
    if a.size < 3 or var <= 1e-24:
        return 0.0, 3.0
    return float((d**3).mean() / var**1.5), float((d**4).mean() / var**2)


def probabilistic_sharpe(sr: float, benchmark: float, n: int, skew: float, kurtosis: float) -> float:
    """The chance that the true Sharpe ratio is above `benchmark`, after n results with this shape."""
    if n < 2:
        return 0.5
    spread = 1 - skew * sr + (kurtosis - 1) / 4 * sr * sr
    if spread <= 0:  # only possible with very few, very odd results
        return 0.5
    return float(norm.cdf((sr - benchmark) * math.sqrt(n - 1) / math.sqrt(spread)))


def best_by_luck(variance: float, trials: int) -> float:
    """The best Sharpe ratio to expect from `trials` ideas that are all worthless.

    `variance` is how much the Sharpe ratios of the tries differ from each other.
    """
    if trials < 2:
        return 0.0
    return math.sqrt(variance) * float(
        (1 - EULER_GAMMA) * norm.ppf(1 - 1 / trials)
        + EULER_GAMMA * norm.ppf(1 - 1 / (trials * math.e)))


def deflated_sharpe(sr: float, n: int, skew: float, kurtosis: float,
                    variance: float, trials: int) -> float:
    """The chance that the true Sharpe ratio is above 0, given that it is the best of many tries."""
    return probabilistic_sharpe(sr, best_by_luck(variance, trials), n, skew, kurtosis)


def summarize(x: Sequence[float], other_sharpes: Sequence[float] = ()) -> dict:
    """All of the above for one series. `other_sharpes`: those of the earlier tries."""
    sr = sharpe(x)
    skew, kurt = shape(x)
    every = [*other_sharpes, sr]
    variance = float(np.var(every, ddof=1)) if len(every) > 1 else 0.0
    return {
        "intervals": len(x),
        "mean": float(np.mean(x)) if len(x) else 0.0,
        "sharpe": sr,
        "chance_above_zero": probabilistic_sharpe(sr, 0.0, len(x), skew, kurt),
        "tries": len(every),
        "best_sharpe_by_luck": best_by_luck(variance, len(every)),
        "chance_above_zero_after_tries": deflated_sharpe(sr, len(x), skew, kurt, variance, len(every)),
    }
