"""Made-up markets where we know the truth, because we planted it.

One invented stock, FLOW. At any moment there may be "pressure" up or down.
Under pressure up, traders add buy orders and pull sell orders at the best
price; under pressure down, the other way round. This is the order flow that a
strategy can see. Now and then the price moves by one cent. The one number that
matters is `link`, set per day:

    link = the chance that a move goes the way of the pressure at that moment.

    0.5  pressure says nothing about the next move (a coin toss)
    0.9  nine moves in ten follow the pressure

Everything else has the same settings in every market: as many moves, as much
pressure, as many uninformed traders. Counting messages does not give the answer
away. Only the volume differs a little (about 15%), because a move that follows
the pressure finds fewer shares in its way.

The output is Nasdaq's ITCH 5.0 format, so it takes the same road as a real day:
parser, tick database, order book, backtester.
"""
from __future__ import annotations

import random
import struct
from collections import deque
from dataclasses import dataclass

STOCK = "FLOW"
SECOND = 1_000_000_000
OPEN = (9 * 3600 + 30 * 60) * SECOND
TICK = 100  # one cent, in 1/10000 dollar


@dataclass(frozen=True)
class World:
    link: float               # see above
    minutes: int = 60
    step_ms: int = 50         # one small thing happens in each step
    pressure_seconds: float = 4.0   # how long pressure lasts, on average
    pressure_share: float = 0.6     # part of the time there is pressure
    moves_per_minute: float = 30.0
    trades_per_second: float = 3.0  # by traders who know nothing
    level_shares: int = 600         # usual size at each price
    start_price: int = 500_000      # 50 dollars


class _Tape:
    """Packs messages, each after its two-byte length."""

    def __init__(self):
        self.out = bytearray()
        self.next_id = 1
        self.match = 1

    def _put(self, kind: bytes, ts: int, body: bytes) -> None:
        m = kind + struct.pack(">HH", 1 if kind != b"S" else 0, 0) + ts.to_bytes(6, "big") + body
        self.out += struct.pack(">H", len(m)) + m

    def system(self, ts: int, code: str) -> None:
        self._put(b"S", ts, code.encode())

    def directory(self, ts: int) -> None:
        self._put(b"R", ts, STOCK.ljust(8).encode() + b"QN" + struct.pack(">I", 100) + b"NC"
                  + b"Z " + b"P" + b"N" + b" " + b"1" + b"N" + struct.pack(">I", 0) + b"N")

    def trading(self, ts: int) -> None:
        self._put(b"H", ts, STOCK.ljust(8).encode() + b"T" + b" " + b"    ")

    def add(self, ts: int, side: str, shares: int, price: int) -> int:
        order, self.next_id = self.next_id, self.next_id + 1
        self._put(b"A", ts, struct.pack(">QcI8sI", order, side.encode(), shares,
                                        STOCK.ljust(8).encode(), price))
        return order

    def execute(self, ts: int, order: int, shares: int) -> None:
        self._put(b"E", ts, struct.pack(">QIQ", order, shares, self.match))
        self.match += 1

    def delete(self, ts: int, order: int) -> None:
        self._put(b"D", ts, struct.pack(">Q", order))


class _Side:
    """The resting orders of one side: price -> queue of [order, shares], oldest first."""

    def __init__(self, tape: _Tape, letter: str):
        self.tape, self.letter = tape, letter
        self.levels: dict[int, deque[list[int]]] = {}

    def shares(self, price: int) -> int:
        return sum(q for _, q in self.levels.get(price, ()))

    def add(self, ts: int, price: int, shares: int) -> None:
        order = self.tape.add(ts, self.letter, shares, price)
        self.levels.setdefault(price, deque()).append([order, shares])

    def pull(self, ts: int, price: int) -> None:
        """The newest order leaves, unless it is the last one at this price."""
        level = self.levels.get(price)
        if level and len(level) > 1:
            self.tape.delete(ts, level.pop()[0])

    def trade(self, ts: int, price: int, shares: int) -> None:
        """Oldest first, as on the exchange."""
        level = self.levels.get(price, deque())
        while shares > 0 and level:
            order, there = level[0]
            now = min(shares, there)
            self.tape.execute(ts, order, now)
            shares -= now
            if now == there:
                level.popleft()
            else:
                level[0][1] -= now
        if not level:
            self.levels.pop(price, None)

    def clear(self, ts: int, price: int) -> None:
        for order, _ in self.levels.pop(price, ()):
            self.tape.delete(ts, order)


def make_day(seed: int, world: World) -> bytes:
    """One day of ITCH messages. The same seed and world always give the same bytes."""
    rng = random.Random(seed)
    tape = _Tape()
    bids, asks = _Side(tape, "B"), _Side(tape, "S")
    start = OPEN - 60 * SECOND
    tape.system(start, "O")
    tape.directory(start)
    tape.trading(start)
    best = world.start_price  # the best buy price; the best sell price is one cent above
    lot = world.level_shares // 6

    def fill(ts: int) -> None:
        """Keeps five prices with orders on each side."""
        for i in range(5):
            for side, price in ((bids, best - i * TICK), (asks, best + (1 + i) * TICK)):
                while side.shares(price) < world.level_shares // 2:
                    side.add(ts, price, lot)

    fill(start)
    tape.system(OPEN, "Q")
    dt = world.step_ms * 1_000_000
    per_step = world.step_ms / 1000
    end_chance = per_step / world.pressure_seconds
    # Balanced so that pressure is there `pressure_share` of the time.
    begin_chance = end_chance * world.pressure_share / (1 - world.pressure_share)
    pressure = 0
    for i in range(world.minutes * 60 * 1000 // world.step_ms):
        ts = OPEN + i * dt + rng.randrange(1, dt // 2)
        # 1. Pressure comes and goes by chance.
        if pressure:
            if rng.random() < end_chance:
                pressure = 0
        elif rng.random() < begin_chance:
            pressure = rng.choice((-1, 1))
        # 2. The flow that everybody can see: one order at the best prices.
        up = pressure == 1 or (pressure == 0 and rng.random() < 0.5)
        grow, shrink = ((bids, best), (asks, best + TICK)) if up else ((asks, best + TICK), (bids, best))
        if rng.random() < 0.5:
            if grow[0].shares(grow[1]) < 2 * world.level_shares:
                grow[0].add(ts, grow[1], lot)
        elif shrink[0].shares(shrink[1]) > world.level_shares // 3:
            shrink[0].pull(ts, shrink[1])
        # 3. Trades by people who know nothing: a coin toss which side.
        if rng.random() < world.trades_per_second * per_step:
            side, price = (bids, best) if rng.random() < 0.5 else (asks, best + TICK)
            if side.shares(price) > lot:  # never the last order, so the price stays
                side.trade(ts, price, lot)
        # 4. Now and then the price moves. Here, and only here, the link counts.
        if rng.random() < world.moves_per_minute / 60 * per_step:
            follows = rng.random() < world.link
            direction = pressure * (1 if follows else -1) if pressure else rng.choice((-1, 1))
            later = ts + 1_000
            if direction > 0:  # buyers take every share at the best sell price, and step up
                asks.trade(later, best + TICK, asks.shares(best + TICK))
                bids.clear(later, best - 4 * TICK)
                best += TICK
            else:
                bids.trade(later, best, bids.shares(best))
                asks.clear(later, best + 5 * TICK)
                best -= TICK
            fill(later)
        else:
            fill(ts)
    tape.system(OPEN + world.minutes * 60 * SECOND, "M")
    return bytes(tape.out)
