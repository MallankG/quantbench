"""The charts of the website must say the same as the results next to them."""
import json
import pathlib

import pytest

RESULTS = pathlib.Path(__file__).resolve().parents[2] / "results"


def test_error_bars_of_the_hedging_chart_match_the_results():
    chart = next(c for c in json.loads((RESULTS / "charts/site.json").read_text()) if c["id"] == "hedging-error")
    real = next(s for s in chart["series"] if s["name"] == "Real prices")
    drawn = {trades: (value, error) for trades, value, error in real["points"]}
    rows = {r["id"]: r["own"] for r in json.loads((RESULTS / "hedging.json").read_text())}
    for trades in (15, 60):
        own = rows[f"hedge-real-error-{trades}"]
        assert drawn[trades] == pytest.approx((own["value"], own["error"]), rel=1e-3)
