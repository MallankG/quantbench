#!/usr/bin/env python3
"""Turns the measured points in results/curves/*.json into the charts of the
website: results/charts/site.json, in the format of docs/CONTRACTS.md, section 6.
It only picks, groups and names numbers. It never computes a new score.
"""
import json
import pathlib

ROOT = pathlib.Path(__file__).parent.parent / "results"


def load(name: str):
    path = ROOT / "curves" / f"{name}.json"
    return json.loads(path.read_text()) if path.exists() else None


def by(rows, key):
    out = {}
    for r in rows:
        out.setdefault(r[key], []).append(r)
    return out


def pricer(rows):
    names = {
        "European call": ["Tree, Leisen-Reimer", "Finite differences", "Tree, Cox-Ross-Rubinstein", "Monte Carlo"],
        "American put": ["Tree, Leisen-Reimer", "Finite differences", "Tree, Cox-Ross-Rubinstein", "Longstaff-Schwartz"],
    }
    for option, methods in names.items():
        found = by([r for r in rows if r["option"] == option], "method")
        yield {
            "id": f"speed-{option.split()[0].lower()}", "suite": "option-speed",
            "title": f"Time against error, {option}",
            "x": {"label": "Time", "unit": "microseconds", "log": True},
            "y": {"label": "Error", "unit": "% of the price", "log": True},
            "series": [{"name": m, "points": sorted([r["micros"], 100 * r["rel_error"]] for r in found[m] if r["rel_error"] > 0)}
                       for m in methods if m in found],
            "note": "Each dot is one setting. Further down and to the left is better.",
        }


def database(rows):
    for threads in (1, 4):
        mine = [r for r in rows if r["threads"] == threads]
        order = list(dict.fromkeys(r["title"] for r in mine))
        yield {
            "id": f"race-{threads}", "suite": "database", "kind": "dots",
            "title": f"12 questions, {threads} thread{'s' if threads > 1 else ''}",
            "x": {"label": "Time", "unit": "ms", "log": True}, "rows": order,
            "series": [{"name": e, "values": [next(([r["ms"]] for r in rs if r["title"] == t), None) for t in order]}
                       for e, rs in by(mine, "engine").items()],
            "note": "Same data, same answers. Further to the left is faster.",
        }


def queue(d):
    stocks = d["stocks"]
    yield {
        "id": "queue-value", "suite": "queue-position", "kind": "dots",
        "title": "What a place in the line is worth",
        "x": {"label": "Value of the order", "unit": "ticks"}, "rows": [s["symbol"] for s in stocks],
        "series": [
            {"name": "Front, December 2025", "values": [[s["front"], s["front_error"]] for s in stocks]},
            {"name": "Back, December 2025", "values": [[s["back"], s["back_error"]] for s in stocks]},
            {"name": "Front, paper (2013)", "values": [[s["paper_front"]] for s in stocks]},
            {"name": "Back, paper (2013)", "values": [[s["paper_back"]] for s in stocks]},
        ],
        "note": "Bars show how much days differ.",
    }


# Half of a 95% interval in standard errors, by the number of days that it was guessed from
# (Student's t, the same numbers as in engine/include/qb/backtest/stats.hpp).
T95 = {2: 12.706, 3: 4.303, 4: 3.182, 5: 2.776, 6: 2.571, 7: 2.447, 8: 2.365}


def hedging(d):
    # The files hold standard errors; a chart shows half of a 95% interval.
    line = lambda rows, y, e=None, wide=1.96: [[r["rebalances"], r[y]] + ([round(wide * r[e], 6)] if e else []) for r in rows]
    few_days = T95[len(d["tape_days"])]
    axes = {"x": {"label": "Trades to stay balanced", "log": True}, "y": {"label": "Error", "unit": "% of the option's price", "log": True}}
    yield {
        "id": "hedging-error", "suite": "hedging", "title": "The rule: four times the trades, half the error", **axes,
        "series": [
            {"name": "Simulated prices", "points": line(d["simulated"], "error", "error_se")},
            {"name": "The rule", "points": line(d["simulated"], "rule")},
            {"name": "Real prices", "points": line(d["tape"], "error", "error_se", few_days)},
            {"name": "Real prices, volatility known ahead", "points": line(d["tape_right_volatility"], "error", "error_se", few_days)},
        ],
        "note": "Nobody knows the volatility ahead: that line only explains the gap.",
    }
    yield {
        "id": "hedging-cost", "suite": "hedging", "title": "Trading costs take back part of what more trades gain",
        "x": axes["x"], "y": {"label": "Typical miss after costs", "unit": "% of the option's price", "log": True},
        "series": [{"name": "Without costs", "points": line(d["simulated"], "error")},
                   {"name": "With costs", "points": line(d["simulated_with_costs"], "total")}],
    }


def maker(d):
    names = {"maker": "Simple maker", "maker_ofi": "Maker with order flow", "avellaneda_stoikov": "Avellaneda and Stoikov"}
    rows = [p for p in d["points"] if p["fill_rule"] == "queue"]
    order = sorted({p["latency_us"] for p in rows})
    say = lambda us: "no delay" if us == 0 else f"{us:g} µs" if us < 1000 else f"{us / 1000:g} ms"
    for what, title in (("before", "Before costs"), ("after", "After costs")):
        yield {
            "id": f"maker-{what}", "suite": "market-maker", "kind": "dots",
            "title": f"{title}, on real Nasdaq days",
            "x": {"label": "Result", "unit": "dollars per stock and day"}, "rows": [say(o) for o in order],
            "series": [{"name": names[s], "values": [next([p[what], p[f"{what}_error"]] for p in ps if p["latency_us"] == o) for o in order]}
                       for s, ps in by(rows, "strategy").items()],
            "note": "One row for each delay. The fees are our assumption.",
        }


def flow(d):
    stocks = sorted(d["by_stock"], key=lambda s: -s["best_out"])
    yield {
        "id": "flow-stocks", "suite": "order-flow", "kind": "dots",
        "title": "Same minute, on data the fit never saw",
        "x": {"label": "Explained", "unit": "%"}, "rows": [s["symbol"] for s in stocks],
        "series": [{"name": "Best price only", "values": [[s["best_out"]] for s in stocks]},
                   {"name": "Ten price levels", "values": [[s["ten_out"]] for s in stocks]}],
    }


def training(d):
    runs = {(r["model"], r["horizon"]): r for r in d["runs"]}
    yield {
        "id": "fi2010-training", "suite": "fi-2010", "title": "Learning, 10 events ahead",
        "x": {"label": "Round of training"}, "y": {"label": "F1 on the part kept aside", "unit": "%"},
        "series": [{"name": n, "points": [[i + 1, v] for i, v in enumerate(runs[k, 10]["val_f1"])]}
                   for k, n in (("mlplob", "MLPLOB"), ("deeplob", "DeepLOB")) if (k, 10) in runs],
    }


charts = []
for name, make in (("pricer-speed", pricer), ("database-race", database), ("queue-position", queue), ("hedging", hedging),
                   ("market-maker-latency", maker), ("order-flow", flow), ("fi-2010", training)):
    data = load(name)
    if data:
        charts += make(data)
for c in charts:
    assert 1 <= len(c["series"]) <= 4, c["id"]
(ROOT / "charts").mkdir(exist_ok=True)
(ROOT / "charts" / "site.json").write_text(json.dumps(charts, indent=1, ensure_ascii=False) + "\n")
print(f"{len(charts)} charts")
