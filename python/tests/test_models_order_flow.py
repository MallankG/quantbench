"""The regressions: worked by hand, a simulated market with a known slope, and no peeking."""
import numpy as np
import pandas as pd
import pytest

from qb_models import order_flow as of


def test_line_and_scores_by_hand():
    x, y = np.array([0.0, 1, 2]), np.array([1.0, 2, 4])
    line = of.fit_line(x, y)
    assert line == pytest.approx([5 / 6, 1.5])
    # squared errors: 1/36 + 4/36 + 1/36; around the average 7/3: 16/9 + 1/9 + 25/9
    assert of.r_squared(y, of.line_at(line, x)) == pytest.approx(1 - (6 / 36) / (42 / 9))
    assert of.adjusted(0.5, 30, 1) == pytest.approx(1 - 0.5 * 29 / 28)
    assert np.isnan(of.r_squared(np.ones(3), np.zeros(3)))
    assert of.r_squared(y, np.full(3, 9.0)) < 0


def test_first_component_finds_the_shared_part():
    rng = np.random.default_rng(1)
    shared = rng.normal(size=5000)
    x = np.column_stack([shared * k for k in (1, 2, 3)]) + 0.01 * rng.normal(size=(5000, 3))
    w = of.first_component(x)
    assert w == pytest.approx([1 / 6, 2 / 6, 3 / 6], abs=1e-3)
    assert np.abs(of.first_component(-x)).sum() == pytest.approx(1)
    assert of.first_component(-x).sum() > 0


def market(slope=0.002, noise=0.0, days=3, symbols=("AAA", "BBB"), seed=1) -> pd.DataFrame:
    """Ten-second bars whose price moves by exactly slope * flow cents, plus noise."""
    rng = np.random.default_rng(seed)
    out = []
    for day in range(days):
        for symbol in symbols:
            start = np.arange(34_200, 55_800, 10)
            flow = np.round(rng.normal(0, 500, len(start)))
            move = 200 * (slope * flow + noise * rng.normal(size=len(start)))
            mid2 = 2_000_000 + np.concatenate([[0], np.cumsum(move)])
            table = {"day": f"d{day}", "symbol": symbol, "start": start, "mid2_open": mid2[:-1], "mid2_close": mid2[1:],
                     "updates": 10, "depth_sum": 10 * 20 * 400, "still": rng.normal(0, 500, len(start))}
            out.append(pd.DataFrame(table | {f: flow * (1 if f == "flow1" else 0.5) for f in of.FLOW}))
    return pd.concat(out, ignore_index=True)


def test_known_slope_without_noise():
    ten = of.ten_second_scores(market())
    assert len(ten) == 3 * 2 * 11 and (ten.bars == 180).all()
    assert ten["all"].to_numpy() == pytest.approx(1)
    assert ten.all_slope.to_numpy() == pytest.approx(0.002)
    assert ten.depth.to_numpy() == pytest.approx(400)
    assert of.average(ten, "still")["mean"] < 3  # made of noise, so it explains nothing


def test_known_share_of_noise():
    # flow moves the price by 0.002 * 500 = 1 cent, noise by 0.5 cents: 1 / 1.25 = 80% is explained
    bars = market(noise=0.5, days=8)
    assert of.average(of.ten_second_scores(bars), "all")["mean"] == pytest.approx(80, abs=1.5)
    one = of.minute_scores(of.minutes(bars))
    for column in ("best_in", "ten_in"):
        assert of.average(one, column)["mean"] == pytest.approx(80, abs=2.5)
    # Out of sample: a little worse, and only ten of the eleven half hours have one before them.
    out = of.average(one, "best_out")
    assert 70 < out["mean"] < 80
    assert (out["count"], out["dropped"]) == (8 * 2 * 10, 8 * 2)
    assert out["error"] > 0


def test_flow_is_divided_by_the_average_depth():
    m = of.minutes(market(days=1, symbols=("AAA",)))
    assert len(m) == 360
    first = market(days=1, symbols=("AAA",)).iloc[:6]
    assert of.scaled_flow(m)[0, 0] == pytest.approx(first.flow1.sum() / 400)
    assert m.mid_open[1] == m.mid_close[0]


def test_out_of_sample_line_never_sees_the_next_window():
    bars = market(noise=0.5, days=1, symbols=("AAA",))
    before = of.minute_scores(of.minutes(bars))
    changed = bars.copy()
    late = changed.start >= of.FIRST + of.HALF_HOUR
    changed.loc[late, of.FLOW] *= -1  # in the second half hour, flow now pushes the wrong way
    after = of.minute_scores(of.minutes(changed))
    assert after.best_in[0] == before.best_in[0]
    assert before.best_out[0] > 0.5 and after.best_out[0] < -1


def test_next_minute_finds_a_real_signal_and_only_then():
    rng = np.random.default_rng(2)
    x = rng.normal(size=(400, 1))
    y = x[:, 0] + 0.1 * rng.normal(size=400)
    score, count = of.rolling_forecast(x, y)
    assert score > 0.95 and count == 370
    # In the simulated market flow moves the same minute only, so the next one is noise.
    ahead = of.next_minute_scores(of.minutes(market(noise=0.5, days=4)))
    assert len(ahead) == 8
    assert -15 < of.average(ahead, "one_lag")["mean"] < 0
    assert of.average(ahead, "seven_lags")["mean"] == pytest.approx(100 * of.noise_score(40), abs=8)


def test_forecast_does_not_peek():
    rng = np.random.default_rng(3)
    x, y = rng.normal(size=(60, 1)), rng.normal(size=60)
    changed = y.copy()
    changed[50:] += 100
    seen = []
    real = of.fit_line
    of.fit_line = lambda a, b: seen.append(b.max()) or real(a, b)
    try:
        of.rolling_forecast(x, changed)
    finally:
        of.fit_line = real
    assert max(seen[:21]) < 50 < max(seen[21:])


def test_windows_without_a_price_or_a_move_are_left_out():
    bars = market(days=1, symbols=("AAA",))
    halted = bars.copy()
    halted.loc[halted.start == of.FIRST, "mid2_open"] = 0
    assert len(of.ten_second_scores(halted)) == 10
    flat = bars.assign(mid2_open=100, mid2_close=100)
    scores = of.ten_second_scores(flat)
    assert scores["all"].isna().all()


def test_error_bar_counts_days_not_windows():
    s = pd.DataFrame({"day": ["a"] * 100 + ["b"] * 100, "v": [0.4] * 100 + [0.6] * 100})
    a = of.average(s, "v")
    assert a["mean"] == pytest.approx(50)
    assert a["error"] == pytest.approx(12.706 * 100 * np.sqrt(0.02) / np.sqrt(2), rel=1e-3)
