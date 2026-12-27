"""Gold answers, first way: one or more query plans for the C++ engine, plus the
little arithmetic that a plan cannot do. Written for all questions in one go,
before gold_b.py.

Each entry: (list of plans, function from the list of row lists to the answer).
"""
from __future__ import annotations

from ask_eval.questions import D1, D2, D3

ALL = ["ACME", "BOLT", "CRUX"]
DAYS = [D1, D2, D3]
NO_CROSS = {"col": "kind", "op": "!=", "value": "cross"}
CROSS = {"col": "kind", "op": "=", "value": "cross"}


def _plan(table, day, symbol, select, **more):
    return {"table": table, "day": day, "symbol": symbol, "select": select, **more}


def trades(day, symbol, *select, **more):
    return _plan("trades", day, symbol, list(select), **more)


def quotes(day, symbol, *select, **more):
    # House rule: trading hours. The recording stops at 10:00, and without an end the
    # last quote would count until midnight.
    more = {"from": "09:30", "to": "10:00", **more}
    return _plan("quotes", day, symbol, list(select), **more)


def events(day, symbol, *select, **more):
    return _plan("events", day, symbol, list(select), **more)


def fn(name, col=None, as_=None):
    out = {"fn": name}
    if col:
        out["col"] = col
    if as_:
        out["as"] = as_
    return out


def is_(col, value, op="="):
    return {"col": col, "op": op, "value": value}


def by(col, direction="desc"):
    return {"col": col, "dir": direction}


COUNT, VOLUME, VWAP = fn("count", as_="n"), fn("sum", "qty", "v"), fn("vwap", as_="p")
MONEY = fn("sum", "notional", "m")
BUY, SELL = is_("aggressor", "buy"), is_("aggressor", "sell")


def first_cell(r):
    return [r[0][0][0]]


def first_row(r):
    return list(r[0][0])


def column(i):
    return lambda r: [row[i] for row in r[0]]


def as_dict(rows, key=0, value=1):
    return {row[key]: row[value] for row in rows}


def _threshold_minutes(r):
    return [sum(row[1] > 75_000 for row in r[0])]


def _buy_share(r):
    shares = {s: 0 for s in ALL}
    total = {s: 0 for s in ALL}
    for symbol, who, v in r[0]:
        total[symbol] += v
        if who == "buy":
            shares[symbol] += v
    best = max(ALL, key=lambda s: shares[s] / total[s])
    return [best, 100 * shares[best] / total[best]]


def _wider(r):
    span = {s: high - low for s, high, low in r[0]}
    best = max(span, key=span.get)
    return [best, span[best]]


def _by_side(r):
    d = as_dict(r[0])
    return [d["buy"], d["sell"]]


def _per(r):  # share of the first plan in the second, percent
    return [100 * r[0][0][0] / r[1][0][0]]


GOLD = [
    # single number
    ([trades(D1, "ACME", VOLUME)], first_cell),
    ([trades(D2, "BOLT", COUNT)], first_cell),
    ([trades(D3, "ACME", VWAP)], first_cell),
    ([trades(D1, "ACME", MONEY)], first_cell),
    ([trades(D2, "CRUX", fn("max", "price"), fn("min", "price"))], first_row),
    ([trades(D1, "BOLT", fn("max", "qty"), where=[NO_CROSS])], first_cell),
    ([events(D3, "ACME", COUNT, where=[is_("type", "add")])], first_cell),
    ([quotes(D1, "ACME", COUNT)], first_cell),
    ([trades(D3, "BOLT", VOLUME, where=[BUY])], first_cell),
    ([trades(D3, "CRUX", fn("last", "price"))], first_cell),
    ([trades(D2, "ACME", fn("avg", "qty"), where=[NO_CROSS])], first_cell),
    ([trades(D1, "ACME", VWAP, where=[SELL])], first_cell),
    ([events(D1, "BOLT", VOLUME, where=[is_("type", "add")])], first_cell),
    ([trades(D1, "ACME", fn("stddev", "price"), where=[NO_CROSS])], first_cell),
    # ranking
    ([trades(D1, ALL, VOLUME, group_by=["symbol"], order_by=[by("v")], limit=1)], lambda r: [r[0][0][0]]),
    ([trades(D2, ALL, COUNT, group_by=["symbol"], order_by=[by("n")], limit=1)], first_row),
    ([trades(D3, ALL, MONEY, group_by=["symbol"], order_by=[by("m")])], column(0)),
    ([quotes(D1, ALL, fn("twavg", "spread", "s"), group_by=["symbol"], order_by=[by("s")], limit=1)], first_cell),
    ([trades(D1, "ACME", VOLUME, where=[NO_CROSS], group_by=["bucket:1m"], order_by=[by("v")], limit=1)], first_cell),
    ([quotes(D1, "ACME", fn("twavg", "spread", "s"), group_by=["bucket:1m"], order_by=[by("s")], limit=1)], first_cell),
    ([trades(D3, "ACME", COUNT, group_by=["bucket:1m"], order_by=[by("n")], limit=3)], column(0)),
    ([trades("all", "CRUX", VOLUME, group_by=["day"], order_by=[by("v")], limit=1)], first_cell),
    ([events(D1, ALL, COUNT, group_by=["symbol"], order_by=[by("n", "asc")], limit=1)], first_row),
    ([trades("all", "ACME", VWAP, group_by=["day"], order_by=[by("p")], limit=1)], first_row),
    ([trades("all", "CRUX", VOLUME, where=[NO_CROSS], group_by=["day", "bucket:5m"], order_by=[by("v")], limit=1)],
     lambda r: r[0][0][:2]),
    # time bucket
    ([trades(D1, "BOLT", VOLUME, **{"from": "09:35", "to": "09:40"})], first_cell),
    ([trades(D2, "CRUX", COUNT, **{"from": "09:30", "to": "09:31"})], first_cell),
    ([trades(D1, "ACME", VWAP, group_by=["bucket:10m"], order_by=[by("bucket", "asc")])], column(1)),
    ([trades(D1, "ACME", VOLUME, where=[NO_CROSS], **{"from": "09:45", "to": "09:50"}),
      trades(D1, "ACME", VOLUME, where=[NO_CROSS])], _per),
    ([trades(D1, "BOLT", VOLUME, where=[NO_CROSS], group_by=["bucket:1m"])], _threshold_minutes),
    ([trades(D2, "ACME", fn("first", "price"), **{"from": "09:45"})], first_cell),
    ([quotes(D1, "BOLT", fn("twavg", "spread"), **{"from": "09:30", "to": "09:35"}),
      quotes(D1, "BOLT", fn("twavg", "spread"), **{"from": "09:55", "to": "10:00"})],
     lambda r: [r[0][0][0], r[1][0][0]]),
    ([trades(D3, "ACME", fn("max", "price"), **{"from": "09:40", "to": "09:50"})], first_cell),
    ([trades(D1, "CRUX", fn("first", "ts"), where=[NO_CROSS])], first_cell),
    ([trades(D2, "ACME", "ts", "price", order_by=[by("price"), by("ts", "asc")], limit=1)], first_cell),
    ([trades(D3, "BOLT", COUNT, group_by=["bucket:100ms"], **{"from": "09:50:00", "to": "09:50:10"})],
     lambda r: [len(r[0])]),
    ([trades(D3, ALL, MONEY, **{"from": "09:30", "to": "09:35"})], first_cell),
    # comparison
    ([trades(D2, ["BOLT", "CRUX"], VOLUME, group_by=["symbol"])],
     lambda r: [as_dict(r[0])["BOLT"] - as_dict(r[0])["CRUX"]]),
    ([quotes([D1, D2], "ACME", fn("twavg", "spread", "s"), group_by=["day"], order_by=[by("s")], limit=1)], first_cell),
    ([trades(D3, ["ACME", "BOLT"], COUNT, group_by=["symbol"])],
     lambda r: [as_dict(r[0])["ACME"] / as_dict(r[0])["BOLT"]]),
    ([trades(D1, ALL, VOLUME, where=[is_("kind", "visible")], group_by=["symbol", "aggressor"])], _buy_share),
    ([trades([D1, D2], "ACME", VWAP, group_by=["day"])], lambda r: [as_dict(r[0])[D2] - as_dict(r[0])[D1]]),
    ([trades("all", "all", VOLUME)], first_cell),
    ([trades("all", "CRUX", fn("avg", "qty"), where=[NO_CROSS], group_by=["day"], order_by=[by("day", "asc")])], column(1)),
    ([events("all", "BOLT", COUNT, where=[is_("type", "delete")], group_by=["day"], order_by=[by("n")], limit=1)], first_cell),
    ([quotes(D2, "BOLT", fn("twavg", "bid_qty"), fn("twavg", "ask_qty"))], first_row),
    ([trades(D3, ["BOLT", "CRUX"], fn("max", "price"), fn("min", "price"), group_by=["symbol"])], _wider),
    ([trades(D3, "ACME", fn("avg", "qty"), where=[is_("aggressor", ["buy", "sell"], "in")], group_by=["aggressor"])], _by_side),
    ([events("all", ALL, COUNT, group_by=["day"], order_by=[by("n")], limit=1)], first_cell),
    # as-of join
    ([trades(D1, "ACME", "qty", "ts", "quote.mid", asof={"table": "quotes", "cols": ["mid"]}, where=[NO_CROSS],
             order_by=[by("qty"), by("ts", "asc")], limit=1)], lambda r: [r[0][0][2]]),
    ([trades(D2, "ACME", fn("avg", "quote.spread"), asof={"table": "quotes", "cols": ["spread"]}, where=[NO_CROSS])], first_cell),
    ([trades(D1, "BOLT", COUNT, asof={"table": "quotes", "cols": ["spread"]},
             where=[NO_CROSS, is_("quote.spread", 0.03, ">")])], first_cell),
    ([trades(D3, "CRUX", fn("last", "quote.bid"), fn("last", "quote.ask"),
             asof={"table": "quotes", "cols": ["bid", "ask"]})], first_row),
    ([trades(D1, "ACME", VOLUME, asof={"table": "quotes", "cols": ["imbalance"]},
             where=[NO_CROSS, is_("quote.imbalance", 0.5, ">")])], first_cell),
    ([trades(D1, "ACME", fn("avg", "quote.imbalance"), asof={"table": "quotes", "cols": ["imbalance"]},
             where=[NO_CROSS], group_by=["aggressor"])], _by_side),
    ([trades(D3, "BOLT", COUNT, asof={"table": "quotes", "cols": ["spread"]},
             where=[NO_CROSS, is_("quote.spread", 0.01)]), trades(D3, "BOLT", COUNT, where=[NO_CROSS])], _per),
    ([trades(D2, "CRUX", fn("avg", "quote.ask_qty"), asof={"table": "quotes", "cols": ["ask_qty"]}, where=[BUY])], first_cell),
    # time-weighted
    ([quotes(D2, "ACME", fn("twavg", "mid"))], first_cell),
    ([quotes(D1, "CRUX", fn("twavg", "spread"), **{"from": "09:40", "to": "09:45"})], first_cell),
    ([quotes(D3, "BOLT", fn("twavg", "bid_qty"))], first_cell),
    ([quotes(D1, "ACME", fn("twavg", "imbalance"))], first_cell),
    ([quotes(D2, ALL, fn("twavg", "spread"), group_by=["symbol"], order_by=[by("symbol", "asc")])], column(1)),
    ([quotes(D3, "ACME", fn("twavg", "spread"), to="09:31")], first_cell),
    ([quotes(D1, "ACME", fn("twavg", "spread"), fn("avg", "spread"))], first_row),
    # auction
    ([trades(D1, "BOLT", fn("first", "price"), where=[CROSS])], first_cell),
    ([trades(D2, "ACME", VOLUME, where=[is_("cross", "O")])], first_cell),
    ([trades(D1, "CRUX", VOLUME, where=[NO_CROSS])], first_cell),
    ([trades(D1, "ACME", VOLUME, where=[CROSS]), trades(D1, "ACME", VOLUME)], _per),
    ([trades(D3, ALL, MONEY, where=[CROSS], group_by=["symbol"], order_by=[by("m")], limit=1)], first_row),
    ([trades(D2, "ACME", VOLUME), trades(D2, "ACME", VOLUME, where=[NO_CROSS])], lambda r: [r[0][0][0], r[1][0][0]]),
    ([trades(D1, "BOLT", fn("last", "price")), trades(D1, "BOLT", fn("first", "price"), where=[CROSS])],
     lambda r: [r[0][0][0] - r[1][0][0]]),
    ([trades("all", "CRUX", fn("first", "price"), where=[CROSS], group_by=["day"], order_by=[by("day", "asc")])], column(1)),
    # hidden
    ([trades(D1, "ACME", COUNT, where=[is_("kind", "hidden")])], lambda r: [r[0][0][0] if r[0] else 0]),
    ([trades(D2, "BOLT", VOLUME, where=[is_("kind", "hidden")]), trades(D2, "BOLT", VOLUME)],
     lambda r: [100 * ((r[0][0][0] if r[0] else 0) or 0) / r[1][0][0]]),
    # loose wording
    ([trades(D1, "BOLT", VOLUME)], first_cell),
    ([quotes(D3, "CRUX", fn("twavg", "spread"))], first_cell),
    ([trades(D2, "ACME", VWAP)], first_cell),
    ([trades(D1, "BOLT", COUNT, where=[SELL])], first_cell),
    ([quotes(D1, "ACME", fn("last", "mid"), to="09:45")], first_cell),
    ([events(D2, "CRUX", COUNT, where=[is_("type", ["delete", "cancel"], "in")])], first_cell),
    ([trades(D2, "BOLT", fn("max", "price"), fn("min", "price"))], lambda r: [r[0][0][0] - r[0][0][1]]),
    ([trades(D3, "ACME", COUNT, **{"from": "09:50", "to": "09:55"})], first_cell),
    ([trades(D2, "ACME", VOLUME, where=[BUY]), trades(D2, "ACME", VOLUME, where=[SELL])],
     lambda r: [r[0][0][0] - r[1][0][0]]),
    # tricks
    ([quotes(D1, "ACME", fn("min", "spread"), **{"from": "09:28", "to": "09:30"})], first_cell),
    ([trades(D1, "BOLT", COUNT, where=[NO_CROSS, is_("qty", 400, ">")])], first_cell),
    ([events(D1, "ACME", COUNT, where=[is_("type", "add"), is_("side", "sell"), is_("price", 187.5, ">=")])], first_cell),
    ([events(D2, "BOLT", COUNT, where=[is_("type", "add")], group_by=["side"], **{"from": "09:40", "to": "09:41"})], _by_side),
    ([quotes(D2, "CRUX", fn("min", "spread"), **{"from": "09:31"})], first_cell),
]
