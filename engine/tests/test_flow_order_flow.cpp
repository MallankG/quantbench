// Order flow imbalance: worked by hand, against a slow version, and added up two ways.
#include <gtest/gtest.h>

#include <map>

#include "le/demo/replay.hpp"
#include "qb/flow/day_books.hpp"
#include "qb/flow/day_source.hpp"
#include "qb/flow/order_flow.hpp"

namespace {
using namespace qb;

Quote quote(Price bid, std::uint64_t bid_qty, Price ask, std::uint64_t ask_qty) {
    return {0, 0, bid, ask, bid_qty, ask_qty};
}

// Every case of the paper's formula, with the answer worked out on paper.
TEST(OrderFlow, ByHand) {
    const Quote was = quote(1000, 300, 1100, 500);
    EXPECT_EQ(quote_flow(was, was), 0);
    EXPECT_EQ(quote_flow(was, quote(1000, 450, 1100, 500)), 150);     // more buyers wait
    EXPECT_EQ(quote_flow(was, quote(1000, 200, 1100, 500)), -100);    // some buyers left
    EXPECT_EQ(quote_flow(was, quote(1000, 300, 1100, 800)), -300);    // more sellers wait
    EXPECT_EQ(quote_flow(was, quote(1000, 300, 1100, 100)), 400);     // sellers were bought up
    EXPECT_EQ(quote_flow(was, quote(1050, 70, 1100, 500)), 70);       // a better bid: all of it
    EXPECT_EQ(quote_flow(was, quote(900, 1000, 1100, 500)), -300);    // the bid is gone: all it had
    EXPECT_EQ(quote_flow(was, quote(1000, 300, 1050, 60)), -60);      // a better ask
    EXPECT_EQ(quote_flow(was, quote(1000, 300, 1200, 9000)), 500);    // the ask is gone
    EXPECT_EQ(quote_flow(was, quote(1050, 10, 1200, 20)), 10 + 500);  // both at once
    EXPECT_EQ(quote_flow(was, quote(0, 0, 1100, 500)), -300);         // nobody buys any more
    EXPECT_EQ(quote_flow(was, quote(1000, 300, 0, 0)), 500);          // nobody sells any more
    EXPECT_EQ(quote_flow(quote(1000, 300, 0, 0), was), -500);         // sellers come back
}

Depth depth(std::vector<DepthLevel> bid, std::vector<DepthLevel> ask) {
    Depth d;
    std::copy(bid.begin(), bid.end(), d.bid.begin());
    std::copy(ask.begin(), ask.end(), d.ask.begin());
    return d;
}

// A new best bid pushes every level down by one, and each level then counts
// as a better price than what stood there.
TEST(OrderFlow, LevelsMoveTogether) {
    const Depth was = depth({{1000, 5}, {900, 7}}, {{1100, 9}});
    const Depth now = depth({{1050, 2}, {1000, 5}, {900, 7}}, {{1100, 9}});
    std::vector<FlowBar> bars;
    BarMaker maker(100, 200, 100);
    const auto keep = [&](const FlowBar& b) { bars.push_back(b); };
    maker.update(50, was, true, keep);
    maker.update(150, now, true, keep);
    maker.advance(200, keep);
    ASSERT_EQ(bars.size(), 1U);
    EXPECT_EQ(bars[0].flow[0], 2);
    EXPECT_EQ(bars[0].flow[1], 5);
    EXPECT_EQ(bars[0].flow[2], 7);  // there was no third bid: price 0
    EXPECT_EQ(bars[0].flow[3], 0);
    EXPECT_EQ(bars[0].still, 0);  // this update moved the best price
    EXPECT_EQ(bars[0].updates, 1U);
    EXPECT_EQ(bars[0].depth_sum, 2U + 5 + 7 + 9);
    EXPECT_EQ(bars[0].mid2_open, 2100);
    EXPECT_EQ(bars[0].mid2_close, 2150);
}

TEST(Bars, EdgesAndEmptyBars) {
    BarMaker maker(100, 400, 100);
    std::vector<FlowBar> bars;
    const auto keep = [&](const FlowBar& b) { bars.push_back(b); };
    const auto book = [](std::uint64_t q) { return depth({{1000, q}}, {{1100, 10}}); };
    maker.update(10, book(1), true, keep);
    maker.update(100, book(4), true, keep);   // exactly at the start: inside the first bar
    maker.update(200, book(9), true, keep);   // exactly at the next start: inside the second
    maker.update(201, book(9), true, keep);   // nothing changed: not an update
    maker.update(400, book(99), true, keep);  // the end is not included
    maker.update(500, book(1), true, keep);
    ASSERT_EQ(bars.size(), 3U);
    EXPECT_EQ(bars[0].flow[0], 3);
    EXPECT_EQ(bars[0].still, 3);
    EXPECT_EQ(bars[1].flow[0], 5);
    EXPECT_EQ(bars[1].updates, 1U);
    EXPECT_EQ(bars[2].flow[0], 0);
    EXPECT_EQ(bars[2].updates, 0U);
    EXPECT_EQ(bars[2].mid2_close, 2100);
    EXPECT_EQ(bars[2].start, 300U);
    EXPECT_THROW(BarMaker(100, 250, 100), std::invalid_argument);
    EXPECT_THROW(BarMaker(100, 200, 0), std::invalid_argument);
}

TEST(Bars, NoMidPriceWhileNotTrading) {
    BarMaker maker(0, 20, 10);
    std::vector<FlowBar> bars;
    const auto keep = [&](const FlowBar& b) { bars.push_back(b); };
    maker.update(5, depth({{1000, 1}}, {{1100, 1}}), false, keep);
    maker.update(15, depth({{1000, 2}}, {{1100, 1}}), true, keep);
    maker.advance(20, keep);
    ASSERT_EQ(bars.size(), 2U);
    EXPECT_EQ(bars[0].mid2_close, 0);
    EXPECT_EQ(bars[1].mid2_open, 0);
    EXPECT_EQ(bars[1].mid2_close, 2100);
}

// The best level from ten-level books must equal the sum over the Quote stream,
// and the same formula written out slowly, on a whole made-up day.
TEST(OrderFlow, DepthAgreesWithTheQuoteStream) {
    const auto day = le::demo::make_day(11, 6);
    const std::uint64_t from = (9 * 3600 + 31 * 60) * kNanos, to = from + 300 * kNanos;
    const auto events = events_of(day.data(), day.size(), "ACME");
    BookBuilder book(1U << 16);
    BarMaker maker(from, to, 10 * kNanos);
    std::vector<FlowBar> bars;
    std::vector<std::int64_t> slow(30, 0);
    Quote last;
    for (const Event& e : events) {
        book.apply(
            e,
            [&](const Quote& q) {
                if (q.ts >= from && q.ts < to) {
                    const auto n = [](std::uint64_t v) { return static_cast<std::int64_t>(v); };
                    std::int64_t f = 0;
                    if (q.bid >= last.bid) f += n(q.bid_qty);
                    if (q.bid <= last.bid) f -= n(last.bid_qty);
                    if (q.ask <= last.ask) f -= n(q.ask_qty);
                    if (q.ask >= last.ask) f += n(last.ask_qty);
                    EXPECT_EQ(f, quote_flow(last, q));
                    slow[(q.ts - from) / (10 * kNanos)] += f;
                }
                last = q;
            },
            [](const Trade&) {});
        maker.update(e.ts, read_depth(book.book()), book.trading(),
                     [&](const FlowBar& b) { bars.push_back(b); });
    }
    maker.advance(to, [&](const FlowBar& b) { bars.push_back(b); });
    ASSERT_EQ(bars.size(), 30U);
    std::uint64_t updates = 0;
    for (std::size_t i = 0; i < bars.size(); ++i) {
        EXPECT_EQ(bars[i].flow[0], slow[i]) << i;
        if (i) {
            EXPECT_EQ(bars[i].mid2_open, bars[i - 1].mid2_close);
        }
        updates += bars[i].updates;
    }
    EXPECT_GT(updates, 1000U);
}

// Depth from the fast ladder against levels summed order by order.
TEST(Depth, SameAsSortingAllOrders) {
    const auto day = le::demo::make_day(5, 3);
    BookBuilder book(1U << 16);
    std::map<OrderId, std::pair<int, std::pair<Price, std::uint64_t>>> orders;
    std::size_t n = 0, checked = 0;
    for (const Event& e : events_of(day.data(), day.size(), "CRUX")) {
        book.apply(e);
        const auto take = [&](OrderId id, std::uint64_t q) {
            auto& left = orders.at(id).second.second;
            if ((left -= q) == 0) orders.erase(id);
        };
        if (e.type == EventType::Add) orders[e.order_id] = {e.side, {e.price, e.qty}};
        if (e.type == EventType::Execute || e.type == EventType::ExecuteAt ||
            e.type == EventType::Cancel)
            take(e.order_id, e.qty);
        if (e.type == EventType::Delete) orders.erase(e.order_id);
        if (e.type == EventType::Replace) {
            const int side = orders.at(e.order_id).first;
            orders.erase(e.order_id);
            orders[e.aux] = {side, {e.price, e.qty}};
        }
        if (++n % 50) continue;
        std::map<Price, std::uint64_t> levels[2];
        for (const auto& [id, o] : orders) levels[o.first][o.second.first] += o.second.second;
        Depth want;
        std::size_t m = 0;
        for (auto it = levels[0].rbegin(); it != levels[0].rend() && m < kFlowLevels; ++it)
            want.bid[m++] = {it->first, it->second};
        m = 0;
        for (auto it = levels[1].begin(); it != levels[1].end() && m < kFlowLevels; ++it)
            want.ask[m++] = {it->first, it->second};
        ASSERT_EQ(read_depth(book.book()), want) << n;
        ++checked;
    }
    EXPECT_GT(checked, 20U);
}

TEST(DaySource, TestDaysStayShut) {
    EXPECT_THROW(DaySource("/data/cuts/2025-12-17.itch", false), std::runtime_error);
    EXPECT_THROW(DaySource("/data/cuts/2025-12-18.itch", false), std::runtime_error);
    EXPECT_THROW(DaySource("/no/such/file", false), std::runtime_error);
    EXPECT_THROW(DaySource("demo:1", false), std::invalid_argument);
    EXPECT_GT(DaySource("demo:1:1", false).size(), 1000U);
}

TEST(WalkDay, RefusesBrokenDaysAndUnknownStocks) {
    const auto day = le::demo::make_day(3, 1);
    const auto trade = [](const StockBook&, const Trade&) {};
    std::size_t events = 0;
    const auto event = [&](const StockBook&, const Event&) { ++events; };
    EXPECT_EQ(walk_day(day.data(), day.size(), {}, trade, event).size(), 3U);
    EXPECT_GT(events, 1000U);
    const auto one = walk_day(day.data(), day.size(), {"BOLT"}, trade, event);
    ASSERT_EQ(one.size(), 1U);
    EXPECT_EQ(one[0]->symbol, "BOLT");
    EXPECT_THROW(walk_day(day.data(), day.size() - 1, {}, trade, event), std::runtime_error);
    EXPECT_THROW(walk_day(day.data(), day.size(), {"NOPE"}, trade, event), std::runtime_error);
}

}  // namespace
