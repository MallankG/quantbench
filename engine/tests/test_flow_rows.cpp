// The rows for the price-move models: worked by hand, and no peeking.
#include <gtest/gtest.h>

#include "le/demo/replay.hpp"
#include "qb/flow/day_books.hpp"
#include "qb/flow/flow_rows.hpp"

namespace {
using namespace qb;

Depth book(Price bid, std::uint64_t bid_qty, Price ask, std::uint64_t ask_qty) {
    Depth d;
    d.bid[0] = {bid, bid_qty};
    d.bid[1] = {bid - 200, 400};
    d.ask[0] = {ask, ask_qty};
    return d;
}
float squash(double shares) { return static_cast<float>(std::asinh(shares / 100)); }

TEST(FlowRows, ByHand) {
    RowMaker maker(2);
    std::vector<FlowRow> rows;
    const auto keep = [&](const FlowRow& r) { rows.push_back(r); };
    maker.update(1'000'000, book(10'000, 100, 10'200, 300), keep);
    maker.update(2'000'000, book(10'000, 200, 10'200, 300), keep);  // the first row has no past
    EXPECT_TRUE(rows.empty());
    maker.update(2'500'000, book(10'000, 200, 10'200, 300), keep);  // no change: does not count
    maker.trade({0, 0, 50, 10'200, 1, TradeKind::Visible, 0});
    maker.trade({0, 0, 20, 10'000, -1, TradeKind::Visible, 0});
    maker.trade({0, 0, 999, 10'100, 0, TradeKind::Hidden, 0});  // nobody knows who started it
    maker.update(3'000'000, book(10'000, 200, 10'200, 250), keep);
    maker.update(5'000'000, book(10'100, 80, 10'200, 250), keep);
    ASSERT_EQ(rows.size(), 1U);
    const FlowRow& r = rows[0];
    EXPECT_EQ(r.ts, 5'000'000U);
    EXPECT_EQ(r.bid, 10'100);
    EXPECT_EQ(r.ask, 10'200);
    EXPECT_FLOAT_EQ(r.x[0], 0.5F);  // ask, cents above the mid price of 1.015
    EXPECT_FLOAT_EQ(r.x[1], squash(250));
    EXPECT_FLOAT_EQ(r.x[2], 0.5F);
    EXPECT_FLOAT_EQ(r.x[3], squash(80));
    EXPECT_FLOAT_EQ(r.x[4], 1.5F);  // no second ask: one cent further, empty
    EXPECT_FLOAT_EQ(r.x[5], 0.0F);
    EXPECT_FLOAT_EQ(r.x[6], 2.5F);
    EXPECT_FLOAT_EQ(r.x[7], squash(400));
    EXPECT_FLOAT_EQ(r.x[40], 0.5F);             // the mid price rose by half a cent
    EXPECT_FLOAT_EQ(r.x[41], squash(50 + 80));  // 50 sellers gone, then a better bid of 80
    EXPECT_FLOAT_EQ(r.x[42], squash(400));      // the second bid moved up from 9,800 to 9,900
    EXPECT_FLOAT_EQ(r.x[43], 0.0F);
    EXPECT_FLOAT_EQ(r.x[44], squash(50 - 20));
    EXPECT_FLOAT_EQ(r.x[45], static_cast<float>(std::log1p(3.0)));  // 3 ms since the last row
    EXPECT_THROW(RowMaker(0), std::invalid_argument);
}

std::vector<FlowRow> rows_of(const std::vector<std::uint8_t>& day, std::uint64_t until) {
    std::vector<FlowRow> rows;
    RowMaker maker;
    walk_day(
        day.data(), day.size(), {"ACME"},
        [&](const StockBook&, const Trade& t) {
            if (t.ts < until) maker.trade(t);
        },
        [&](const StockBook& s, const Event& e) {
            if (e.ts < until && s.book.trading())
                maker.update(e.ts, read_depth(s.book.book()),
                             [&](const FlowRow& r) { rows.push_back(r); });
        });
    return rows;
}

TEST(FlowRows, LaterEventsNeverChangeEarlierRows) {
    const auto day = le::demo::make_day(9, 8);
    const auto all = rows_of(day, ~0ULL);
    const auto some = rows_of(day, (9 * 3600 + 34 * 60) * kNanos);
    ASSERT_GT(some.size(), 100U);
    ASSERT_GT(all.size(), some.size());
    for (std::size_t i = 0; i < some.size(); ++i) {
        ASSERT_EQ(all[i].ts, some[i].ts);
        ASSERT_EQ(all[i].x, some[i].x);
    }
    for (const FlowRow& r : all) {
        ASSERT_LT(r.bid, r.ask);
        for (const float v : r.x) ASSERT_TRUE(std::isfinite(v));
    }
}

TEST(FlowRows, NamesAreUnique) {
    auto names = row_feature_names();
    EXPECT_EQ(names[0], "ask_distance_1");
    EXPECT_EQ(names.back(), "time_gap");
    std::sort(names.begin(), names.end());
    EXPECT_EQ(std::adjacent_find(names.begin(), names.end()), names.end());
    EXPECT_FALSE(names[0].empty());
}

}  // namespace
