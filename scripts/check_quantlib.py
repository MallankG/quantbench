#!/usr/bin/env python3
"""Checks our prices against QuantLib, an independent open-source library.

    pip install QuantLib
    cmake --build engine/build --target qb_price
    python3 scripts/check_quantlib.py [path to qb_price]

Random options, a fixed seed, and three questions: does our formula match theirs, does
our grid match their high-precision American engine, and do our Greeks match?
"""
import json
import pathlib
import random
import subprocess
import sys

import QuantLib as ql

ROOT = pathlib.Path(__file__).resolve().parent.parent
QB_PRICE = sys.argv[1] if len(sys.argv) > 1 else str(ROOT / "engine/build/apps/qb_price")
TODAY = ql.Date(2, 1, 2025)
ql.Settings.instance().evaluationDate = TODAY
DAYS = ql.Actual365Fixed()


def theirs(o):
    """QuantLib's price and Greeks. Its dates are whole days, so years is days / 365."""
    curve = lambda rate: ql.YieldTermStructureHandle(ql.FlatForward(TODAY, rate, DAYS))
    vol = ql.BlackVolTermStructureHandle(ql.BlackConstantVol(TODAY, ql.NullCalendar(), o["vol"], DAYS))
    process = ql.BlackScholesMertonProcess(ql.QuoteHandle(ql.SimpleQuote(o["spot"])), curve(o["dividend"]),
                                           curve(o["rate"]), vol)
    payoff = ql.PlainVanillaPayoff(ql.Option.Call if o["type"] == "call" else ql.Option.Put, o["strike"])
    end = TODAY + o["days"]
    if o["style"] == "european":
        option = ql.VanillaOption(payoff, ql.EuropeanExercise(end))
        option.setPricingEngine(ql.AnalyticEuropeanEngine(process))
        return [option.NPV(), option.delta(), option.gamma(), option.vega(), option.theta()]
    option = ql.VanillaOption(payoff, ql.AmericanExercise(TODAY, end))
    option.setPricingEngine(ql.QdFpAmericanEngine(process, ql.QdFpAmericanEngine.highPrecisionScheme()))
    return [option.NPV()]


def ours(o):
    args = [f"--{k}={o[k]!r}".replace("'", "") for k in ("type", "style", "spot", "strike", "rate", "dividend", "vol")]
    args += [f"--years={o['days'] / 365!r}", "--paths=1000", "--json=1"]
    return json.loads(subprocess.run([QB_PRICE, *args], check=True, capture_output=True, text=True).stdout)


rng = random.Random(7)
worst = {"formula price": 0.0, "formula Greeks": 0.0, "American reference": 0.0, "American tree": 0.0,
         "American grid": 0.0}
note = lambda name, gap: worst.__setitem__(name, max(worst[name], abs(gap)))
COUNT = 200
for i in range(COUNT):
    o = {"type": rng.choice(["put", "call"]), "style": "european" if i % 2 else "american", "spot": 100.0,
         "strike": round(rng.uniform(70, 140), 2), "rate": round(rng.uniform(0.005, 0.1), 4),
         "dividend": round(rng.uniform(0, 0.08), 4), "vol": round(rng.uniform(0.1, 0.6), 3),
         "days": rng.randint(20, 900)}
    q, answer = theirs(o), ours(o)
    formula, tree, grid = answer["methods"][:3]
    if o["style"] == "european":
        note("formula price", formula["price"] - q[0])
        for name, value in zip(("delta", "gamma", "vega", "theta"), q[1:]):
            note("formula Greeks", formula[name] - value)
    else:
        note("American reference", answer["reference"] - q[0])
        note("American tree", tree["price"] - q[0])
        note("American grid", grid["price"] - q[0])

print(f"BENCHOP American puts, QuantLib {ql.__version__}, high-precision engine, next to our fine grid")
for spot in (90.0, 100.0, 110.0):
    o = {"type": "put", "style": "american", "spot": spot, "strike": 100.0, "rate": 0.03, "dividend": 0.0,
         "vol": 0.15, "days": 365}
    price, mine = theirs(o)[0], ours(o)["reference"]
    note("American reference", mine - price)
    print(f"  stock {spot:.0f}: {price:.9f}  {mine:.9f}")

LIMITS = {"formula price": 1e-10, "formula Greeks": 1e-9, "American reference": 2e-5, "American tree": 1e-2,
          "American grid": 2e-3}
print(f"largest gaps over {COUNT} random options on a 100 dollar stock")
for name, gap in worst.items():
    print(f"  {name:20s} {gap:.1e}  (allowed {LIMITS[name]:.0e})")
sys.exit(any(worst[name] > LIMITS[name] for name in worst))
