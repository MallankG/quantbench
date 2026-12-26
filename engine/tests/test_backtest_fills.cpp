// Days small enough to work out every fill on paper. The comments do that.
// Common start: at 0 us there is a buy queue at 10.00 and a sell queue at 10.02.
// We decide at 0 us and our order lands at 10 us, unless a test says otherwise.
#include <gtest/gtest.h>

#include "backtest_tape.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

Tape start() {
    Tape t;
    t.at(0).sell(1, 500, 10.02);
    t.buy(2, 300, 10.00);
    return t;
}
struct Outcome {
    std::vector<Fill> fills;
    OrderDesk::Stats stats;
    std::optional<RestingOrder> bid, ask;
};
Outcome run(const Tape& t, Scripted s, SessionConfig c = small_session()) {
    Backtester<Scripted> b(c, std::move(s));
    play(b, t.events);
    return {b.desk().fills(), b.desk().stats(), b.desk().resting(Side::Buy),
            b.desk().resting(Side::Sell)};
}
Fill bought(std::uint64_t us, double price, Qty qty, Cause c) {
    return {kTen + us * 1'000, Side::Buy, dollars(price), qty, c};
}
using Fills = std::vector<Fill>;

TEST(BacktestFills, BackOfTheQueueWaitsForEverybodyAhead) {
    Tape t = start();
    t.at(20).buy(3, 200, 10.00);  // arrives after ours (ours landed at 10)
    t.at(30).trade(2, 300);       // the order ahead of us trades: not our turn
    t.at(40).trade(3, 50);        // the order behind us is hit: ours would have gone first
    const Outcome r = run(t, always(bid(10.00, 100)));
    EXPECT_EQ(r.fills, (Fills{bought(40, 10.00, 50, Cause::Behind)}));
    ASSERT_TRUE(r.bid);
    EXPECT_EQ(r.bid->left, 50U);
}
TEST(BacktestFills, PartialFillsAddUpToOurSizeAndNoMore) {
    Tape t = start();
    t.at(20).buy(3, 900, 10.00);
    t.at(30).trade(3, 30);   // 30 of our 100
    t.at(40).trade(3, 50);   // 80. Now 20 are left, less than half, so a new 100 is asked for
    t.at(41).trade(3, 500);  // before that lands: only the 20 that are left
    const Outcome r = run(t, always(bid(10.00, 100)));
    EXPECT_EQ(r.fills,
              (Fills{bought(30, 10.00, 30, Cause::Behind), bought(40, 10.00, 50, Cause::Behind),
                     bought(41, 10.00, 20, Cause::Behind)}));
}
TEST(BacktestFills, ACancelAheadMovesUsUp) {
    Tape t = start();
    t.at(20).buy(3, 200, 10.00);
    t.at(25).remove(2);  // the 300 ahead of us leave
    Backtester<Scripted> b(small_session(), always(bid(10.00, 100)));
    play(b, {t.events.begin(), t.events.end() - 1});
    EXPECT_EQ(b.book().shares_ahead(*b.desk().resting(Side::Buy)), 300U);
    b.on_event(t.events.back());
    EXPECT_EQ(b.book().shares_ahead(*b.desk().resting(Side::Buy)), 0U);
    Tape next = t;
    next.at(30).trade(3, 200);  // hits the order behind us, so we are first
    b.on_event(next.events.back());
    EXPECT_EQ(b.desk().fills(), (Fills{bought(30, 10.00, 100, Cause::Behind)}));
}
TEST(BacktestFills, AReplacedOrderGoesToTheBackEvenAtTheSamePrice) {
    Tape t = start();
    t.at(20).replace(2, 4, 300, 10.00);  // was ahead of us, is now behind us
    t.at(30).trade(4, 60);
    const Outcome r = run(t, always(bid(10.00, 100)));
    EXPECT_EQ(r.fills, (Fills{bought(30, 10.00, 60, Cause::Behind)}));
}
TEST(BacktestFills, WeLoseOurPlaceWhenWeMoveAwayAndBack) {
    Tape t = start();
    t.at(20).buy(3, 100, 10.00);  // behind our first order
    t.at(30).sell(5, 10, 10.05);  // nothing changes at the best prices ...
    t.at(31).cancel(1, 1);        // ... now it does: ask for 9.99
    t.at(50).cancel(1, 1);        // landed at 41. Ask for 10.00 again
    t.at(70).trade(3, 100);       // landed at 60, so order 3 is now ahead of us
    int step = 0;
    const Outcome r = run(t, {[&](const View& v) {
                              step = v.ts < kTen + 31'000 ? 0 : v.ts < kTen + 50'000 ? 1 : 2;
                              return step == 1 ? bid(9.99, 100) : bid(10.00, 100);
                          }});
    EXPECT_TRUE(r.fills.empty());
    ASSERT_TRUE(r.bid);
    EXPECT_EQ(r.bid->price, dollars(10.00));
}
TEST(BacktestFills, TradeThroughFillsBothRules) {
    for (const FillRule rule : {FillRule::Queue, FillRule::Strict}) {
        Tape t = start();
        t.buy(3, 500, 9.99);
        t.at(20).trade(2, 300);  // our price, but the order ahead of us
        t.at(20).trade(3, 40);   // the same seller goes on to 9.99, below our 10.00
        const Outcome r = run(t, always(bid(10.00, 100)), small_session(10, rule));
        EXPECT_EQ(r.fills, (Fills{bought(20, 10.00, 40, Cause::Through)}));
    }
}
TEST(BacktestFills, StrictIgnoresTradesAtOurPrice) {
    Tape t = start();
    t.at(20).buy(3, 200, 10.00);
    t.at(40).trade(3, 200);
    EXPECT_TRUE(run(t, always(bid(10.00, 100)), small_session(10, FillRule::Strict)).fills.empty());
}
TEST(BacktestFills, TheSellSideIsTheMirrorImage) {
    Tape t = start();
    t.at(20).sell(3, 200, 10.02);
    t.at(30).trade(1, 500);  // ahead of us
    t.at(30).trade(3, 70);   // behind us
    const Outcome r = run(t, always(ask(10.02, 100)));
    EXPECT_EQ(r.fills, (Fills{{kTen + 30'000, Side::Sell, dollars(10.02), 70, Cause::Behind}}));
}
TEST(BacktestFills, ANewOrderHasNoEffectBeforeItLands) {
    Tape t = start();
    t.at(5).buy(3, 200, 10.00);  // ours lands at 10, so this one is ahead of us
    t.at(6).buy(4, 100, 9.99);
    t.at(9).trade(4, 100);  // below 10.00, but we are not there yet
    t.at(20).trade(3, 200);
    EXPECT_TRUE(run(t, always(bid(10.00, 100))).fills.empty());
}
TEST(BacktestFills, AtTheSameNanosecondTheRealEventGoesFirst) {
    Tape t = start();
    t.at(10).buy(3, 200, 10.00);  // ours lands at 10 as well: we come second
    t.at(20).trade(3, 200);
    EXPECT_TRUE(run(t, always(bid(10.00, 100))).fills.empty());
}
// We ask for a cancel at 30, and it lands at 40.
Outcome race(std::uint64_t trade_us) {
    Tape t = start();
    t.at(20).buy(3, 200, 10.00);
    t.at(30).cancel(1, 1);  // the reason to cancel
    t.at(trade_us).trade(3, 200);
    t.at(60).cancel(1, 1);
    return run(
        t, {[](const View& v) { return v.ts < kTen + 30'000 ? bid(10.00, 100) : le::Quotes{}; }});
}
TEST(BacktestFills, ACancelCanLoseTheRace) {
    const Outcome lost = race(39);
    EXPECT_EQ(lost.fills, (Fills{bought(39, 10.00, 100, Cause::Behind)}));
    EXPECT_EQ(lost.stats.too_late, 1U);
    const Outcome won = race(41);
    EXPECT_TRUE(won.fills.empty());
    EXPECT_EQ(won.stats.too_late, 0U);
    EXPECT_FALSE(won.bid);
}
TEST(BacktestFills, PostOnlyIsRefusedWhenItWouldTradeAtOnce) {
    Tape t = start();
    t.at(5).sell(3, 100, 10.01);  // we decided on 10.01 at 0, when nobody sold there
    t.at(20).cancel(1, 1);
    const Outcome r = run(
        t, {[](const View& v) { return v.ts < kTen + 5'000 ? bid(10.01, 100) : le::Quotes{}; }});
    EXPECT_TRUE(r.fills.empty());
    EXPECT_FALSE(r.bid);
    EXPECT_EQ(r.stats.refused, 1U);
}
TEST(BacktestFills, AnOrderPostedAtOurPriceWouldHaveTraded) {
    Tape t = start();
    t.at(20).remove(2);           // everybody else leaves 10.00. No trade happens
    t.at(25).sell(3, 60, 10.00);  // a seller posts there. In real life it would have hit us
    EXPECT_EQ(run(t, always(bid(10.00, 100))).fills, (Fills{bought(25, 10.00, 60, Cause::Posted)}));
    EXPECT_TRUE(run(t, always(bid(10.00, 100)), small_session(10, FillRule::Strict)).fills.empty());
}
TEST(BacktestFills, HiddenTrades) {
    Tape t = start();
    t.at(20).hidden(40, 10.01);  // better than our price: somebody else got it
    t.at(30).hidden(40, 10.00);  // our price, but order 2 is ahead and did not trade
    t.at(40).remove(2);
    t.at(50).hidden(30, 10.00);  // our price, nobody visible ahead: visible goes first
    t.at(60).hidden(20, 9.98);   // worse than our price
    EXPECT_EQ(run(t, always(bid(10.00, 100))).fills,
              (Fills{bought(50, 10.00, 30, Cause::Hidden), bought(60, 10.00, 20, Cause::Through)}));
    EXPECT_EQ(run(t, always(bid(10.00, 100)), small_session(10, FillRule::Strict)).fills,
              (Fills{bought(60, 10.00, 20, Cause::Through)}));
}
TEST(BacktestFills, ExecutionsAtAnotherPrice) {
    Tape t = start();
    t.at(20).buy(3, 200, 10.00);
    Event& e = t.at(30).put(EventType::ExecuteAt, 3, 50, 10.01);  // behind us, a better price
    e.flag = 1;
    t.at(40).put(EventType::ExecuteAt, 3, 50, 10.00);  // flag 0: part of an auction
    EXPECT_EQ(run(t, always(bid(10.00, 100))).fills, (Fills{bought(30, 10.00, 50, Cause::Behind)}));
}
TEST(BacktestFills, AuctionsAndHaltsNeverFillUs) {
    Tape t = start();
    t.at(20).buy(3, 200, 10.00);
    t.at(30).state('H');
    t.at(35).sell(6, 100, 9.90);  // in a halt the book may cross. Nobody trades
    t.at(40).trade(3, 200);
    t.at(50).put(EventType::Cross, 0, 1'000, 9.50).code = 'H';
    const Outcome r = run(t, always(bid(10.00, 100)));
    EXPECT_TRUE(r.fills.empty());
    EXPECT_FALSE(r.bid);  // pulled
}
TEST(BacktestFills, WhatIsLeftAtTheEndIsSoldLevelByLevel) {
    Tape t = start();
    t.buy(4, 1'000, 9.98);
    t.at(20).buy(3, 400, 10.00);
    t.at(30).trade(3, 400);            // we buy 400
    t.at(3'600'000'000).cancel(1, 1);  // 11:00, the session is over: decide to sell
    t.at(3'600'000'010).cancel(1, 1);  // the order lands now, and the real event goes first
    t.at(3'600'000'011).cancel(1, 1);  // 300 shares are wanted at 10.00, the rest gets 9.98
    SessionConfig c = small_session();
    c.desk.risk.max_order_qty = 400;
    const Outcome r =
        run(t, {[](const View& v) { return v.position == 0 ? bid(10.00, 400) : le::Quotes{}; }}, c);
    const std::uint64_t ts = kTen + 3'600'000'011'000;
    EXPECT_EQ(r.fills, (Fills{bought(30, 10.00, 400, Cause::Behind),
                              {ts, Side::Sell, dollars(10.00), 300, Cause::Closing},
                              {ts, Side::Sell, dollars(9.98), 100, Cause::Closing}}));
}
}  // namespace
