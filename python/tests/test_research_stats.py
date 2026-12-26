import math

import numpy as np
import pytest
from scipy.stats import norm

from research import stats

# Bailey and Lopez de Prado (2014), "A numerical example": a yearly Sharpe ratio of 2.5
# on 1,250 days, 250 days a year. The paper's text gives three results:
#   "only a 90% chance" with 100 tries; 0.9505 with 46 tries; and, had the results been
#   normal, the same 0.9505 with 88 tries.
# Its inputs: the tries differ with variance 1/2 (yearly), skewness -3, kurtosis 10.
DAILY = 2.5 / math.sqrt(250)
VARIANCE = 0.5 / 250


@pytest.mark.parametrize("tries, skew, kurtosis, published, digits", [
    (100, -3, 10, 0.90, 2), (46, -3, 10, 0.9505, 4), (88, 0, 3, 0.9505, 4)])
def test_the_papers_own_example(tries, skew, kurtosis, published, digits):
    got = stats.deflated_sharpe(DAILY, 1250, skew, kurtosis, VARIANCE, tries)
    assert round(got, digits) == published


def test_best_by_luck_matches_a_simulation():
    rng = np.random.default_rng(1)
    for tries in (5, 20, 100):
        best = rng.normal(0, 0.1, size=(40_000, tries)).max(axis=1).mean()
        assert stats.best_by_luck(0.01, tries) == pytest.approx(best, rel=0.03)


def test_one_try_needs_no_correction():
    assert stats.best_by_luck(0.01, 1) == 0
    assert (stats.deflated_sharpe(0.1, 500, 0, 3, 0.01, 1)
            == stats.probabilistic_sharpe(0.1, 0, 500, 0, 3))


def test_worthless_series_are_not_called_sure_too_often():
    """With no real effect, "95% sure" may happen about 5% of the time."""
    rng = np.random.default_rng(2)
    sure = [stats.summarize(x)["chance_above_zero"] >= 0.95 for x in rng.standard_t(5, size=(4_000, 180))]
    assert 0.03 < np.mean(sure) < 0.07


def test_more_tries_lower_the_chance():
    x = np.random.default_rng(3).normal(0.15, 1, 200)
    few = stats.summarize(x, [0.0, 0.1])["chance_above_zero_after_tries"]
    many = stats.summarize(x, [0.0, 0.1] * 20)["chance_above_zero_after_tries"]
    assert many < few < stats.summarize(x)["chance_above_zero_after_tries"]


def test_plain_numbers():
    assert stats.sharpe([1, 2, 3]) == 2.0
    assert stats.shape([1, 2, 3]) == (0.0, pytest.approx(1.5))
    s = stats.summarize([1.0, 2.0, 3.0, 4.0] * 5)
    assert s["mean"] == 2.5 and s["intervals"] == 20 and s["tries"] == 1
    by_hand = norm.cdf(s["sharpe"] * math.sqrt(19)
                       / math.sqrt(1 + (1.64 - 1) / 4 * s["sharpe"] ** 2))  # skew 0, kurtosis 1.64
    assert s["chance_above_zero"] == pytest.approx(by_hand)


@pytest.mark.parametrize("x", [[], [1.0], [0.0] * 50, [3.3] * 50])
def test_nothing_to_measure(x):
    s = stats.summarize(x)
    assert s["sharpe"] == 0 and s["chance_above_zero"] == 0.5
