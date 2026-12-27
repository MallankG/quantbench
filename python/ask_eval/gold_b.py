"""Gold answers, second way: plain Python over the raw events (tape.py).

No query plan and no C++ in here. Written from the question text and the house
rules alone, after gold_a.py was put aside.
"""
from __future__ import annotations

import statistics
from bisect import bisect_left
from collections import Counter

from ask_eval.questions import D1, D2, D3
from ask_eval.tape import SECOND, Quote, Tape, Trade, clock

STOCKS, DAYS = ["ACME", "BOLT", "CRUX"], [D1, D2, D3]
OPEN, END = clock("9:30"), clock("10:00")
MINUTE = 60 * SECOND
Tapes = dict[tuple[str, str], Tape]


# --- small helpers ---

def shares(ts: list[Trade]) -> int:
    return sum(t.qty for t in ts)


def money(ts: list[Trade]) -> float:
    return sum(t.qty * t.price for t in ts) / 10_000


def vwap(ts: list[Trade]) -> float:
    return money(ts) / shares(ts)


def no_auction(ts: list[Trade]) -> list[Trade]:
    return [t for t in ts if t.kind != "cross"]


def by(ts: list[Trade], who: str) -> list[Trade]:
    return [t for t in ts if t.aggressor == who]


def within(items, start: str, end: str):
    a, b = clock(start), clock(end)
    return [x for x in items if a <= x.ts < b]


def hhmm(ns: int) -> str:
    return f"{ns // (3600 * SECOND):02}:{ns // MINUTE % 60:02}"


def spread(q: Quote) -> float | None:
    return (q.ask - q.bid) / 10_000 if q.bid and q.ask else None


def mid(q: Quote) -> float | None:
    return (q.ask + q.bid) / 20_000 if q.bid and q.ask else None


def imbalance(q: Quote) -> float | None:
    total = q.bid_qty + q.ask_qty
    return (q.bid_qty - q.ask_qty) / total if total else None


def over_time(t: Tape, value, start: int = OPEN, end: int = END) -> float:
    """Average of a quote value, weighted by how long each quote lasted inside the window."""
    total = lasted = 0.0
    for i, q in enumerate(t.quotes):
        until = t.quotes[i + 1].ts if i + 1 < len(t.quotes) else end
        time = min(until, end) - max(q.ts, start)
        v = value(q)
        if time > 0 and v is not None:
            total += v * time
            lasted += time
    return total / lasted


def before(t: Tape, trade: Trade) -> Quote:
    """The last quote from an earlier message than the trade."""
    return t.quotes[bisect_left(t.quotes, trade.seq, key=lambda q: q.seq) - 1]


def at(t: Tape, time: str) -> Quote:
    return [q for q in t.quotes if q.ts < clock(time)][-1]


def average(values) -> float:
    return statistics.fmean(v for v in values if v is not None)


def top(counts: Counter, n: int = 1) -> list:
    """The n best keys. A tie at the edge would make the question unfair, so it is an error."""
    order = counts.most_common(n + 1)
    values = [v for _, v in order]
    if len(set(values)) != len(values):
        raise ValueError(f"a tie: {order}")
    return [k for k, _ in order[:n]]


def per_minute(ts, weigh=lambda x: 1) -> Counter:
    out = Counter()
    for x in ts:
        out[hhmm(x.ts)] += weigh(x)
    return out


# --- the answers, in the order of the questions ---

def answers(t: Tapes) -> list[list]:
    def tr(day, stock) -> list[Trade]:
        return t[day, stock].trades

    def ev(day, stock, *types):
        return [e for e in t[day, stock].events if not types or e.type in types]

    def open_price(day, stock):
        return next(x for x in tr(day, stock) if x.kind == "cross").price / 10_000

    def high(ts):
        return max(x.price for x in ts) / 10_000

    def low(ts):
        return min(x.price for x in ts) / 10_000

    def volume_by(day, ts=lambda x: x):
        return Counter({s: shares(ts(tr(day, s))) for s in STOCKS})

    out: list[list] = []
    a = out.append

    # single number
    a([shares(tr(D1, "ACME"))])
    a([len(tr(D2, "BOLT"))])
    a([vwap(tr(D3, "ACME"))])
    a([money(tr(D1, "ACME"))])
    a([high(tr(D2, "CRUX")), low(tr(D2, "CRUX"))])
    a([max(x.qty for x in no_auction(tr(D1, "BOLT")))])
    a([len(ev(D3, "ACME", "add"))])
    a([sum(q.ts >= OPEN for q in t[D1, "ACME"].quotes)])
    a([shares(by(tr(D3, "BOLT"), "buy"))])
    a([tr(D3, "CRUX")[-1].price / 10_000])
    x = no_auction(tr(D2, "ACME"))
    a([shares(x) / len(x)])
    a([vwap(by(tr(D1, "ACME"), "sell"))])
    a([sum(e.qty for e in ev(D1, "BOLT", "add"))])
    a([statistics.stdev(x.price / 10_000 for x in no_auction(tr(D1, "ACME")))])

    # ranking
    a(top(volume_by(D1)))
    counts = Counter({s: len(tr(D2, s)) for s in STOCKS})
    a([top(counts)[0], max(counts.values())])
    a(top(Counter({s: money(tr(D3, s)) for s in STOCKS}), 3))
    a(top(Counter({s: over_time(t[D1, s], spread) for s in STOCKS})))
    a(top(per_minute(no_auction(tr(D1, "ACME")), lambda x: x.qty)))
    a(top(Counter({hhmm(m): over_time(t[D1, "ACME"], spread, m, m + MINUTE)
                   for m in range(OPEN, END, MINUTE)})))
    a(top(per_minute(tr(D3, "ACME")), 3))
    a(top(Counter({d: shares(tr(d, "CRUX")) for d in DAYS})))
    messages = {s: len(ev(D1, s)) for s in STOCKS}
    fewest = min(messages, key=messages.get)
    a([fewest, messages[fewest]])
    prices = {d: vwap(tr(d, "ACME")) for d in DAYS}
    best = max(prices, key=prices.get)
    a([best, prices[best]])
    windows = Counter()
    for d in DAYS:
        for x in no_auction(tr(d, "CRUX")):
            windows[d, hhmm(x.ts // (5 * MINUTE) * 5 * MINUTE)] += x.qty
    a(list(top(windows)[0]))

    # time bucket
    a([shares(within(tr(D1, "BOLT"), "9:35", "9:40"))])
    a([len(within(tr(D2, "CRUX"), "9:30", "9:31"))])
    a([vwap(within(tr(D1, "ACME"), *w)) for w in (("9:30", "9:40"), ("9:40", "9:50"), ("9:50", "10:00"))])
    x = no_auction(tr(D1, "ACME"))
    a([100 * shares(within(x, "9:45", "9:50")) / shares(x)])
    a([sum(v > 75_000 for v in per_minute(no_auction(tr(D1, "BOLT")), lambda x: x.qty).values())])
    a([next(x for x in tr(D2, "ACME") if x.ts >= clock("9:45")).price / 10_000])
    a([over_time(t[D1, "BOLT"], spread, OPEN, clock("9:35")), over_time(t[D1, "BOLT"], spread, clock("9:55"), END)])
    a([high(within(tr(D3, "ACME"), "9:40", "9:50"))])
    first = no_auction(tr(D1, "CRUX"))[0].ts
    a([f"{hhmm(first)}:{first // SECOND % 60:02}"])
    x = tr(D2, "ACME")
    a([hhmm(next(y for y in x if y.price == max(z.price for z in x)).ts)])
    a([len({x.ts // (SECOND // 10) for x in within(tr(D3, "BOLT"), "9:50", "9:50:10")})])
    a([sum(money(within(tr(D3, s), "9:30", "9:35")) for s in STOCKS)])

    # comparison
    a([shares(tr(D2, "BOLT")) - shares(tr(D2, "CRUX"))])
    a([D1 if over_time(t[D1, "ACME"], spread) > over_time(t[D2, "ACME"], spread) else D2])
    a([len(tr(D3, "ACME")) / len(tr(D3, "BOLT"))])
    part = {}
    for s in STOCKS:
        seen = [x for x in tr(D1, s) if x.kind == "visible"]
        part[s] = 100 * shares(by(seen, "buy")) / shares(seen)
    best = max(part, key=part.get)
    a([best, part[best]])
    a([vwap(tr(D2, "ACME")) - vwap(tr(D1, "ACME"))])
    a([sum(shares(x.trades) for x in t.values())])
    a([shares(no_auction(tr(d, "CRUX"))) / len(no_auction(tr(d, "CRUX"))) for d in DAYS])
    a(top(Counter({d: len(ev(d, "BOLT", "delete")) for d in DAYS})))
    a([over_time(t[D2, "BOLT"], lambda q: q.bid_qty), over_time(t[D2, "BOLT"], lambda q: q.ask_qty)])
    ranges = {s: high(tr(D3, s)) - low(tr(D3, s)) for s in ("BOLT", "CRUX")}
    a([max(ranges, key=ranges.get), max(ranges.values())])
    a([average(x.qty for x in by(tr(D3, "ACME"), who)) for who in ("buy", "sell")])
    a(top(Counter({d: sum(len(ev(d, s)) for s in STOCKS) for d in DAYS})))

    # as-of join
    tape = t[D1, "ACME"]
    x = no_auction(tape.trades)
    biggest = next(y for y in x if y.qty == max(z.qty for z in x))
    a([mid(before(tape, biggest))])
    tape = t[D2, "ACME"]
    a([average(spread(before(tape, y)) for y in no_auction(tape.trades))])
    tape = t[D1, "BOLT"]
    a([sum(before(tape, y).ask - before(tape, y).bid > 300 for y in no_auction(tape.trades))])
    q = before(t[D3, "CRUX"], tr(D3, "CRUX")[-1])
    a([q.bid / 10_000, q.ask / 10_000])
    tape = t[D1, "ACME"]
    a([sum(y.qty for y in no_auction(tape.trades) if imbalance(before(tape, y)) > 0.5)])
    a([average(imbalance(before(tape, y)) for y in by(tape.trades, who)) for who in ("buy", "sell")])
    tape = t[D3, "BOLT"]
    x = no_auction(tape.trades)
    a([100 * sum(before(tape, y).ask - before(tape, y).bid == 100 for y in x) / len(x)])
    tape = t[D2, "CRUX"]
    a([average(before(tape, y).ask_qty for y in by(tape.trades, "buy"))])

    # time-weighted
    a([over_time(t[D2, "ACME"], mid)])
    a([over_time(t[D1, "CRUX"], spread, clock("9:40"), clock("9:45"))])
    a([over_time(t[D3, "BOLT"], lambda q: q.bid_qty)])
    a([over_time(t[D1, "ACME"], imbalance)])
    a([over_time(t[D2, s], spread) for s in STOCKS])
    a([over_time(t[D3, "ACME"], spread, OPEN, OPEN + MINUTE)])
    a([over_time(t[D1, "ACME"], spread), average(spread(q) for q in t[D1, "ACME"].quotes if q.ts >= OPEN)])

    # auction
    a([open_price(D1, "BOLT")])
    a([shares([x for x in tr(D2, "ACME") if x.kind == "cross"])])
    a([shares(no_auction(tr(D1, "CRUX")))])
    x = tr(D1, "ACME")
    a([100 * (shares(x) - shares(no_auction(x))) / shares(x)])
    sizes = {s: money([x for x in tr(D3, s) if x.kind == "cross"]) for s in STOCKS}
    best = max(sizes, key=sizes.get)
    a([best, sizes[best]])
    a([shares(tr(D2, "ACME")), shares(no_auction(tr(D2, "ACME")))])
    a([tr(D1, "BOLT")[-1].price / 10_000 - open_price(D1, "BOLT")])
    a([open_price(d, "CRUX") for d in DAYS])

    # hidden
    a([sum(x.kind == "hidden" for x in tr(D1, "ACME"))])
    a([100 * shares([x for x in tr(D2, "BOLT") if x.kind == "hidden"]) / shares(tr(D2, "BOLT"))])

    # loose wording
    a([shares(tr(D1, "BOLT"))])
    a([over_time(t[D3, "CRUX"], spread)])
    a([vwap(tr(D2, "ACME"))])
    a([len(by(tr(D1, "BOLT"), "sell"))])
    a([mid(at(t[D1, "ACME"], "9:45"))])
    a([len(ev(D2, "CRUX", "delete", "cancel"))])
    a([high(tr(D2, "BOLT")) - low(tr(D2, "BOLT"))])
    a([len(within(tr(D3, "ACME"), "9:50", "9:55"))])
    a([shares(by(tr(D2, "ACME"), "buy")) - shares(by(tr(D2, "ACME"), "sell"))])

    # tricks
    a([min(spread(q) for q in within(t[D1, "ACME"].quotes, "9:28", "9:30") if spread(q) is not None)])
    a([sum(x.qty > 400 for x in no_auction(tr(D1, "BOLT")))])
    a([sum(e.side == "sell" and e.price >= 1_875_000 for e in ev(D1, "ACME", "add"))])
    added = within(ev(D2, "BOLT", "add"), "9:40", "9:41")
    a([sum(e.side == side for e in added) for side in ("buy", "sell")])
    a([min(spread(q) for q in t[D2, "CRUX"].quotes if q.ts >= clock("9:31") and spread(q) is not None)])
    return out
