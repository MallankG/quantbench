"""A second, separate reading of the tape, in plain Python.

The gold answers are worked out twice. One way asks the C++ engine. The other way
is this file: it takes the raw events of a stock and builds the order book, the
quotes and the trades itself. It shares no code with the engine, so a mistake in
one does not hide in the other. It is slow, and that is fine.

Times are ns since midnight. Prices are in 1/10000 dollar, 0 = nobody there.
"""
from __future__ import annotations

import struct
from collections import defaultdict
from dataclasses import dataclass

SECOND = 1_000_000_000


@dataclass(slots=True)
class Event:
    seq: int
    ts: int
    type: str
    order_id: int = 0
    aux: int = 0
    qty: int = 0
    price: int = 0
    side: str = "buy"
    flag: int = 0
    code: str = "none"


@dataclass(slots=True)
class Quote:
    seq: int
    ts: int
    bid: int
    ask: int
    bid_qty: int
    ask_qty: int


@dataclass(slots=True)
class Trade:
    seq: int
    ts: int
    qty: int
    price: int
    aggressor: str  # buy, sell, unknown
    kind: str       # visible, hidden, cross
    cross: str = "none"


def clock(text: str) -> int:
    """"09:30" or "09:30:15" to ns since midnight."""
    parts = [int(p) for p in text.split(":")] + [0]
    return (parts[0] * 3600 + parts[1] * 60 + parts[2]) * SECOND


class _Side:
    def __init__(self, better):
        self.better = better  # max for buyers, min for sellers
        self.levels: dict[int, int] = defaultdict(int)
        self.best = 0

    def change(self, price: int, shares: int) -> None:
        self.levels[price] += shares
        if self.levels[price] <= 0:
            del self.levels[price]
            if price == self.best:
                self.best = self.better(self.levels) if self.levels else 0
        elif self.best == 0 or self.better(price, self.best) == price:
            self.best = price

    def top(self) -> tuple[int, int]:
        return self.best, self.levels[self.best] if self.best else 0


class Tape:
    """One stock on one day."""

    def __init__(self, events: list[Event]):
        self.events = events
        self.quotes: list[Quote] = []
        self.trades: list[Trade] = []
        orders: dict[int, list] = {}  # id -> [side, shares, price]
        sides = {"buy": _Side(max), "sell": _Side(min)}
        last = (0, 0, 0, 0)

        def shrink(order_id: int, shares: int) -> None:
            order = orders[order_id]
            order[1] -= shares
            sides[order[0]].change(order[2], -shares)
            if order[1] <= 0:
                del orders[order_id]

        for e in events:
            if e.type == "add":
                orders[e.order_id] = [e.side, e.qty, e.price]
                sides[e.side].change(e.price, e.qty)
            elif e.type in ("execute", "execute_at"):
                side, _, price = orders[e.order_id]
                if e.type == "execute" or e.flag:
                    self.trades.append(Trade(e.seq, e.ts, e.qty, price if e.type == "execute" else e.price,
                                             "sell" if side == "buy" else "buy", "visible"))
                shrink(e.order_id, e.qty)
            elif e.type == "cancel":
                shrink(e.order_id, e.qty)
            elif e.type == "delete":
                shrink(e.order_id, orders[e.order_id][1])
            elif e.type == "replace":
                side = orders[e.order_id][0]
                shrink(e.order_id, orders[e.order_id][1])
                orders[e.aux] = [side, e.qty, e.price]
                sides[side].change(e.price, e.qty)
            elif e.type == "hidden":
                self.trades.append(Trade(e.seq, e.ts, e.qty, e.price, "unknown", "hidden"))
            elif e.type == "cross" and e.qty:
                self.trades.append(Trade(e.seq, e.ts, e.qty, e.price, "unknown", "cross", e.code))
            (bid, bid_qty), (ask, ask_qty) = sides["buy"].top(), sides["sell"].top()
            if (bid, ask, bid_qty, ask_qty) != last:
                last = (bid, ask, bid_qty, ask_qty)
                self.quotes.append(Quote(e.seq, e.ts, bid, ask, bid_qty, ask_qty))


def read_itch(data: bytes) -> dict[str, list[Event]]:
    """Nasdaq ITCH 5.0, each message after a two-byte length: stock -> its events."""
    names: dict[int, str] = {}
    out: dict[str, list[Event]] = defaultdict(list)
    at = seq = 0
    while at + 2 <= len(data):
        size, = struct.unpack_from(">H", data, at)
        m = data[at + 2:at + 2 + size]
        at += 2 + size
        kind, locate, ts = chr(m[0]), struct.unpack_from(">H", m, 1)[0], int.from_bytes(m[5:11], "big")
        e = None
        if kind == "R":
            names[locate] = m[11:19].decode().rstrip()
        elif kind in "AF":
            order, side, qty, _, price = struct.unpack_from(">QcI8sI", m, 11)
            e = Event(seq, ts, "add", order, qty=qty, price=price, side="buy" if side == b"B" else "sell")
        elif kind == "E":
            order, qty, match = struct.unpack_from(">QIQ", m, 11)
            e = Event(seq, ts, "execute", order, match, qty)
        elif kind == "C":
            order, qty, match, printable, price = struct.unpack_from(">QIQcI", m, 11)
            e = Event(seq, ts, "execute_at", order, match, qty, price, flag=int(printable == b"Y"))
        elif kind == "X":
            e = Event(seq, ts, "cancel", *struct.unpack_from(">Q", m, 11), qty=struct.unpack_from(">I", m, 19)[0])
        elif kind == "D":
            e = Event(seq, ts, "delete", *struct.unpack_from(">Q", m, 11))
        elif kind == "U":
            old, new, qty, price = struct.unpack_from(">QQII", m, 11)
            e = Event(seq, ts, "replace", old, new, qty, price)
        elif kind == "P":
            _, _, qty, _, price, match = struct.unpack_from(">QcI8sIQ", m, 11)
            e = Event(seq, ts, "hidden", aux=match, qty=qty, price=price)
        elif kind == "Q":
            qty, _, price, match, code = struct.unpack_from(">Q8sIQc", m, 11)
            e = Event(seq, ts, "cross", aux=match, qty=qty, price=price, code=code.decode())
        elif kind == "H":
            e = Event(seq, ts, "action", code=chr(m[19]))
        if e:
            out[names[locate]].append(e)
        seq += 1
    return dict(out)
