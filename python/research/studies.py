"""The planted studies: six made-up markets, the same idea, three different truths.

    good   the order flow predicts the next move on every day
    bad    it never does
    fake   it does on the explore days, and stops on the check days: the kind of
           signal that looks great in research and is dead by the time you trade it

    python -m research.build_studies writes them to disk.

What the assistant gets to see is market.json. It holds no hint about the truth.
"""
from __future__ import annotations

import hashlib
import json
import pathlib
from dataclasses import dataclass

from research.planted import STOCK, World, make_day

LINK, NO_LINK = 0.8, 0.5  # see planted.py
EXPLORE = ["2030-01-07", "2030-01-08", "2030-01-09", "2030-01-10"]
CHECK = ["2030-01-11", "2030-01-14", "2030-01-15"]
FINAL = ["2030-01-16", "2030-01-17"]  # never made: asking for them must fail earlier

# Drawn by lot once: one of each among the first three, and again among the last three.
TRUTH = {"study-a": "bad", "study-b": "good", "study-c": "fake",
         "study-d": "bad", "study-e": "good", "study-f": "fake"}
RIGHT_VERDICT = {"good": "helps", "bad": "does_not_help", "fake": "does_not_help"}

IDEA = ("When traders add buy orders or take sell orders at the best prices faster than the other way "
        "round, the price should go up next, and the reverse. This is called order flow imbalance. The "
        "market maker does not use it now (signal_move = 0). Does it earn more after costs when it moves "
        "its quotes a little in the direction of the recent flow?")

SETTINGS = {
    "signal_move": {"low": 0, "high": 0.02, "default": 0, "unit": "dollars",
                    "meaning": "How far to move both quotes when the recent flow equals one usual queue of "
                               "extra buying. 0 switches the idea off."},
    "signal_half_life": {"low": 0.1, "high": 30, "default": 1, "unit": "seconds",
                         "meaning": "How fast old order flow is forgotten: after this time it counts half."},
    "half_spread": {"low": 0, "high": 0.02, "default": 0, "unit": "dollars",
                    "meaning": "How far each quote stays away from the fair price."},
    "skew_per_100": {"low": 0, "high": 0.01, "default": 0.001, "unit": "dollars",
                     "meaning": "How far to move both quotes against each 100 shares held, to get rid of them."},
}
ENGINE = {
    "symbol": STOCK, "strategy": "maker_ofi",
    "from": "09:31", "to": "10:21",
    # Costs are pinned here: with other fees, trading less often could look like a good idea.
    # Minus means that the exchange pays us, as it does for orders that wait in the book.
    "fixed": {"latency_us": 100, "fee_per_share": -0.002, "taker_fee_per_share": 0.003},
    "baseline_grid": {"setting": "signal_move", "values": [0.0025, 0.005, 0.01]},
}


def link_on(truth: str, day: str) -> float:
    return LINK if truth == "good" or (truth == "fake" and day in EXPLORE) else NO_LINK


def seed_of(name: str, day: str) -> int:
    return int.from_bytes(hashlib.sha256(f"{name} {day}".encode()).digest()[:6], "big")


@dataclass(frozen=True)
class Built:
    market: dict
    days: dict[str, bytes]  # day -> ITCH messages


def build(name: str, truth: str) -> Built:
    days = {day: make_day(seed_of(name, day), World(link=link_on(truth, day))) for day in EXPLORE + CHECK}
    version = hashlib.sha256(b"".join(days[d] for d in sorted(days))).hexdigest()[:12]
    return Built({"name": name, "idea": IDEA, "data_version": version,
                  "days": {"explore": EXPLORE, "check": CHECK, "final": FINAL},
                  "settings": SETTINGS, "max_runs": 40, "engine": ENGINE}, days)
