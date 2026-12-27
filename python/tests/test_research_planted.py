"""The planted markets hold what they say, seen through a reader that knows nothing about them."""
import dataclasses

import pytest

from ask_eval.tape import SECOND, Tape, read_itch
from research.planted import OPEN, STOCK, World, make_day


def tape(seed, link, minutes=20):
    return Tape(read_itch(make_day(seed, World(link=link, minutes=minutes)))[STOCK])


def follows(t: Tape, window=2 * SECOND):
    """How often the price moves the way of the flow in the seconds BEFORE the move.

    Flow, as Cont, Kukanov and Stoikov measure it: shares that joined or left the
    best prices, buyers minus sellers, while the prices themselves stood still. The
    trades of the move itself carry its own time, so they are left out: they would
    "predict" what is already happening."""
    right = moves = 0
    flow = []  # (time, change)
    for a, b in zip(t.quotes, t.quotes[1:]):
        if b.ts < OPEN or not (a.bid and a.ask):
            continue
        if (a.bid, a.ask) == (b.bid, b.ask):
            flow.append((b.ts, (b.bid_qty - a.bid_qty) - (b.ask_qty - a.ask_qty)))
        elif b.bid != a.bid and b.bid and b.ask:
            seen = sum(f for ts, f in flow if b.ts - window < ts < b.ts)
            if abs(seen) >= 200:
                moves += 1
                right += (seen > 0) == (b.bid > a.bid)
            flow = []
    return right / moves, moves


def test_the_flow_predicts_only_where_it_was_planted():
    strong, n = follows(tape(1, 0.9))
    nothing, m = follows(tape(1, 0.5))
    assert n > 80 and m > 80
    assert strong > 0.65
    assert 0.35 < nothing < 0.62


def test_worlds_look_alike_from_outside():
    """Same settings, so about the same activity, whatever the link is."""
    a, b = tape(3, 0.9), tape(3, 0.5)

    def moves(t):
        return sum(x.bid != y.bid for x, y in zip(t.quotes, t.quotes[1:]))
    assert len(a.events) == pytest.approx(len(b.events), rel=0.05)
    assert moves(a) == pytest.approx(moves(b), rel=0.1)
    assert len(a.trades) == pytest.approx(len(b.trades), rel=0.25)


def test_the_book_is_sane_all_day():
    t = tape(5, 0.9)
    day = [q for q in t.quotes if q.ts > OPEN]
    # A move takes many messages in the same nanosecond. Between them the spread is wider.
    settled = [a for a, b in zip(day, day[1:]) if a.ts != b.ts]
    assert all(q.ask - q.bid == 100 and q.bid_qty > 0 and q.ask_qty > 0 for q in settled)
    assert all(a.ts <= b.ts for a, b in zip(t.events, t.events[1:]))
    assert t.trades[-1].ts < OPEN + 20 * 60 * SECOND


def test_same_seed_same_bytes():
    w = World(link=0.7, minutes=2)
    assert make_day(9, w) == make_day(9, w) != make_day(10, w)
    assert make_day(9, w) != make_day(9, dataclasses.replace(w, link=0.2))
