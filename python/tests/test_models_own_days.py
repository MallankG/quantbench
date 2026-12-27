"""Labels, costs, the keep-or-drop rule, the lock on the test days, and a whole small run on made-up days."""
import json
import os
import pathlib
import subprocess

import numpy as np
import pytest
import torch

from qb_models import own_days as od

DATASET = pathlib.Path(os.environ.get("QB_BUILD", pathlib.Path(__file__).parents[2] / "build")) / "apps" / "qb_dataset"
needs_build = pytest.mark.skipif(not DATASET.exists(), reason="build qb_dataset first, or set QB_BUILD")


def test_smooth_change_against_a_slow_loop():
    rng = np.random.default_rng(1)
    mid = 5000 + np.cumsum(rng.integers(-1, 2, 300)) * 0.5
    for h in (3, 10, 50):
        k, fast = min(10, h), od.smooth_change(mid, h)
        for t in range(300):
            if t < k - 1 or t + h >= 300:
                assert np.isnan(fast[t])
            else:
                now, later = np.mean(mid[t - k + 1:t + 1]), np.mean(mid[t + h - k + 1:t + h + 1])
                assert fast[t] == pytest.approx(later / now - 1, abs=1e-12)
    assert np.isnan(od.smooth_change(mid[:12], 10)).all()


def test_labels():
    assert od.to_labels(np.array([0.2, 0.1, 0, -0.1, -0.2]), 0.1).tolist() == [0, 1, 1, 1, 2]


def test_after_costs_by_hand():
    view = {"move": np.array([2.0, -1.0, 3.0, 9.0]), "half_spread": np.array([0.5, 0.5, 1.0, 0.5]),
            "day": np.array([0, 0, 1, 1])}
    r = od.after_costs(np.array([0.9, -0.8, -0.7, 0.1]), 0.5, view)
    assert r["signals"] == 3
    assert r["move"] == pytest.approx((2 + 1 - 3) / 3)
    assert r["after"] == pytest.approx((1.5 + 0.5 - 4) / 3)
    assert r["by_day"] == {0: pytest.approx(1.0), 1: pytest.approx(-4.0)}
    assert od.after_costs(np.zeros(4), 0.5, view)["signals"] == 0


def side(*by_day):
    return {"X": {"signals": 10, "half_spread": 0.5, "after": float(np.mean(by_day)), "by_day": dict(enumerate(by_day))}}


@pytest.mark.parametrize("network,line,keep", [
    ((0.3, 0.2), (0.1, 0.1), True),
    ((0.3, 0.2), (0.1, 0.25), False),    # worse on one of the two days
    ((-0.1, -0.1), (-0.3, -0.3), False),  # better, but it still loses money
])
def test_verdict(network, line, keep):
    v = od.verdict(side(*network), side(*line))
    assert v["keep_network"] is keep
    assert v["network_after_costs"] == pytest.approx(np.mean(network) / 0.5)


def test_final_run_needs_a_reason_the_second_time(tmp_path, monkeypatch):
    monkeypatch.setattr(od.results, "commit", lambda: "abc")
    marker = tmp_path / "FINAL_RUN.json"
    od.claim_final_run(marker, None)
    with pytest.raises(SystemExit):
        od.claim_final_run(marker, None)
    od.claim_final_run(marker, "the disk was full")
    assert [e["why"] for e in json.loads(marker.read_text())] == ["first run", "the disk was full"]


def test_one_claim_gives_one_final_score(tmp_path, monkeypatch):
    # Nothing real is opened here: the scoring is a stand-in.
    monkeypatch.setattr(od.results, "commit", lambda: "abc")
    monkeypatch.setattr(od, "apply_frozen", lambda *_: {"verdict": {}})
    monkeypatch.setattr(od, "write_results", lambda *_: None)
    run = lambda *more: monkeypatch.setattr("sys.argv", ["own_days", "final", f"--out={tmp_path}", *more]) or od.main()
    with pytest.raises(SystemExit):
        run()  # not claimed
    run("--claim")
    run()
    with pytest.raises(SystemExit):
        run()  # the claim is used up
    run("--claim", "--again=a mistake in the label")
    run()


@pytest.fixture(scope="module")
def rows(tmp_path_factory):
    root = tmp_path_factory.mktemp("rows")
    for i, day in enumerate(("d1", "d2", "d3")):
        subprocess.run([DATASET, f"demo:{40 + i}:6", f"--out={root / day}", "--from=09:30"], check=True, capture_output=True)
    return root


@needs_build
def test_rows_from_cpp(rows):
    r = od.read_rows(rows / "d1" / "ACME.qbs")
    assert len(r) > 500 and r["x"].shape[1] == len(od.names())
    column = {n: r["x"][:, i] for i, n in enumerate(od.names())}
    spread = (r["ask"] - r["bid"]) / 100
    assert column["ask_distance_1"] == pytest.approx(spread / 2)  # so the names and the columns agree
    assert column["bid_distance_1"] == pytest.approx(spread / 2)
    mid = (r["ask"] + r["bid"]) / 200
    assert column["mid_change"][1:] == pytest.approx(np.diff(mid), abs=1e-4)
    assert (column["time_gap"] >= 0).all()
    short = rows / "short.qbs"
    short.write_bytes((rows / "d1" / "ACME.qbs").read_bytes()[:-1000])
    with pytest.raises(ValueError):
        od.read_rows(short)


@needs_build
def test_programs_refuse_the_test_days(tmp_path):
    r = subprocess.run([DATASET, "/data/cuts/2025-12-17.itch", f"--out={tmp_path}"], capture_output=True, text=True)
    assert r.returncode == 1 and "test day" in r.stderr


@needs_build
def test_windows_stay_inside_one_day(rows):
    s = od.Stock(rows, "ACME", ("d1", "d2"))
    v = s.view(10)
    first, second = s.lengths
    assert v["rows"].min() == od.WINDOW - 1
    assert v["rows"][v["day"] == 0].max() == first - 10 - 1
    assert v["rows"][v["day"] == 1].min() == first + od.WINDOW - 1
    assert v["rows"][v["day"] == 1].max() == first + second - 10 - 1
    assert np.isfinite(v["change"]).all()
    # The straight line's sums start again each day, too.
    line = s.line_inputs()
    assert line[first, :5] == pytest.approx(s.x[first, od.SIGNED], abs=1e-4)
    assert line[first + 4, 5:10] == pytest.approx(s.x[first:first + 5, od.SIGNED].sum(axis=0), rel=1e-4, abs=1e-3)


@needs_build
def test_pooled_windows_keep_each_stock_apart(rows):
    stocks = [od.Stock(rows, s, ("d1", "d2")) for s in ("ACME", "BOLT")]
    scales = [od.standard(s.x) for s in stocks]
    both = od.pooled(stocks, scales, [1e-5, 2e-5], 10)
    a, b = (s.view(10) for s in stocks)
    assert len(both) == len(a["rows"]) + len(b["rows"])
    x, y = both.batch(torch.tensor([len(a["rows"]) + 7]))  # the eighth window of the second stock
    end = b["rows"][7]
    mean, std = scales[1]
    assert x[0].numpy() == pytest.approx((stocks[1].x[end - od.WINDOW + 1:end + 1] - mean) / std)
    assert y[0] == od.to_labels(b["change"][7], 2e-5)


@needs_build
def test_tune_freeze_and_apply(rows, tmp_path, monkeypatch):
    monkeypatch.setattr(od, "TRAIN", ("d1", "d2"))
    monkeypatch.setattr(od, "CHOOSE", ("d3",))
    monkeypatch.setattr(od, "HORIZONS", (10,))
    monkeypatch.setattr(od, "NETWORK", od.Settings(round_windows=640, max_rounds=1, val_stride=4))
    od.tune(rows, tmp_path, ("ACME", "BOLT"))
    tuned = json.loads((tmp_path / "h10" / "tuned.json").read_text())["stocks"]["ACME"]
    r = od.apply_frozen(rows, tmp_path, ("d3",))
    # The same day scored through the files gives the numbers from training.
    for name in ("line", "network"):
        assert r[name]["ACME"]["f1"] == pytest.approx(tuned[name]["f1"], abs=0.2)
        assert r[name]["ACME"]["after"] == pytest.approx(tuned[name]["after"], abs=0.02)
    model = tmp_path / "h10" / "ACME.qbm"
    model.write_bytes(model.read_bytes()[:-64] + bytes(64))
    with pytest.raises(SystemExit):
        od.apply_frozen(rows, tmp_path, ("d3",))
