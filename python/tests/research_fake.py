"""A stand-in for the C++ backtester: made-up profits with a known answer, and a list of opened days."""
import json
import random

from research.lab import DayResult, Market

DAYS = {"explore": ["2030-01-07", "2030-01-08", "2030-01-09"],
        "check": ["2030-01-10", "2030-01-11"], "final": ["2030-01-14", "2030-01-15"]}


def market_file(folder, days=DAYS, **more):
    path = folder / "market.json"
    path.write_text(json.dumps({
        "name": "study-x", "idea": "Lean with the order flow.", "data_version": "fake-1", "days": days,
        "settings": {
            "lean": {"low": 0, "high": 5, "default": 0, "unit": "cents", "meaning": "how much"},
            "shares": {"low": 100, "high": 500, "default": 100, "unit": "shares", "meaning": "size",
                       "whole": True}},
        "engine": {"baseline_grid": {"setting": "lean", "values": [1, 2, 3]}}, **more}))
    return Market.load(path)


class FakeBacktester:
    """`gain` dollars a minute per unit of lean, on the days in
    `works_on`. On other days leaning only costs money, 0.4 dollars a minute per unit."""
    version = "fake"

    def __init__(self, gain, works_on):
        self.gain, self.works_on, self.opened = gain, set(works_on), []

    def run(self, day, settings):
        self.opened.append(day)
        if settings["shares"] == 500:
            raise RuntimeError("engine fell over")
        base = random.Random(day)
        noise = random.Random(f"{day} {sorted(settings.items())}")
        lean = settings["lean"]
        gain = self.gain * lean if day in self.works_on else -0.4 * lean
        profit = [base.gauss(0, 10) + gain + (noise.gauss(0, 2) if lean else 0) for _ in range(60)]
        return DayResult(profit=profit, fills=7, before_costs=sum(profit) + 3)
