// The queue-position study and the formula next to it.
#include <gtest/gtest.h>

#include "backtest_tape.hpp"
#include "qb/backtest/queue_model.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

TEST(BacktestStats, ErrorBars) {
    const Moments m = by_day({1, 2, 3, 4, 5});
    EXPECT_DOUBLE_EQ(m.mean, 3);
    EXPECT_NEAR(m.sd(), std::sqrt(2.5), 1e-12);
    EXPECT_NEAR(m.half95(), 2.776 * std::sqrt(2.5 / 5), 1e-9);
    EXPECT_NEAR(t95(32), 2.040, 0.003);
    EXPECT_NEAR(t95(1'000), 1.962, 0.003);
    EXPECT_TRUE(std::isinf(by_day({1}).half95()));  // one day has no error bar
}

// One pair of test orders, placed at 10:00:00.000010 (`to` is 1 ns after `from`). Before
// it: 500 for sale at 10.02 and 300 wanted at 10.00. The day is built for the buy side
// and mirrored for the sell side, so the random choice of the side does not matter.
struct Pair {
    TestOrder back, front;
};
Pair study(const std::function<void(Tape&, bool buy, double px)>& rest) {
    QueueStudyConfig c;
    c.orders = 1;
    c.from = kTen + 10'000;
    c.to = c.from + 1;
    Pair pair;
    for (const bool buy : {true, false}) {
        Tape t;
        t.at(0).sell(1, buy ? 500 : 300, 10.02);
        t.buy(2, buy ? 300 : 500, 10.00);
        t.at(20);
        rest(t, buy, buy ? 10.00 : 10.02);
        QueueStudy s(c, 1U << 10);
        for (const Event& e : t.events) s.on_event(e);
        s.finish();
        EXPECT_EQ(s.orders().size(), 2U);
        for (const TestOrder& o : s.orders())
            if ((o.order.side == Side::Buy) == buy) (o.front ? pair.front : pair.back) = o;
    }
    return pair;
}
void add(Tape& t, bool buy, OrderId id, std::uint64_t qty, double price) {
    buy ? t.buy(id, qty, price) : t.sell(id, qty, price);
}

TEST(QueueStudy, ValueIsReadOneMinuteAfterTheFill) {
    const Pair p = study([](Tape& t, bool buy, double px) {
        const OrderId first = buy ? 2 : 1;
        const double sign = buy ? 1 : -1;
        add(t, buy, 3, 200, px);
        t.at(1'000'000).trade(first, 100);  // the front is filled. The back still waits
        t.at(2'000'000).trade(first, 200);
        t.at(3'000'000).trade(3, 1);  // hits an order behind the back one
        // The whole market moves 2 cents in our favor, 61.5 s after 10:00: after the
        // front's minute is over (61 s), and before the back's (63 s).
        t.at(61'500'000);
        add(t, buy, 4, 100, px + sign * 0.01);
        t.remove(buy ? 1 : 2);
        add(t, !buy, 5, 100, px + sign * 0.05);
        t.at(90'000'000).cancel(5, 1);
    });
    // Front: bought at 10.00, mid price then 10.01: one tick, plus 0.3 rebate.
    EXPECT_EQ(p.front.end, TestOrder::End::Filled);
    EXPECT_NEAR(p.front.value, 1.3, 1e-9);
    EXPECT_NEAR(p.front.half_spread, 1.0, 1e-9);
    // Back: the mid price is (10.01 + 10.05) / 2 = 10.03 by then: three ticks.
    EXPECT_EQ(p.back.end, TestOrder::End::Filled);
    EXPECT_NEAR(p.back.value, 3.3, 1e-9);
    EXPECT_EQ(p.back.ahead, 300);
}
TEST(QueueStudy, ABetterPriceCancelsBoth) {
    const Pair p = study([](Tape& t, bool buy, double px) {
        add(t, buy, 3, 100, px + (buy ? 0.01 : -0.01));
        t.at(30).trade(3, 100);
        t.at(40).trade(buy ? 2 : 1, 300);
    });
    EXPECT_EQ(p.front.end, TestOrder::End::Outbid);
    EXPECT_EQ(p.back.end, TestOrder::End::Outbid);
    EXPECT_EQ(p.back.value, 0);
}
TEST(QueueStudy, WhenEverybodyElseCancelsSoDoWe) {
    const Pair p = study([](Tape& t, bool buy, double px) {
        add(t, buy, 3, 100, px - (buy ? 0.01 : -0.01));
        t.at(30).remove(buy ? 2 : 1);
        t.at(40).trade(3, 100);  // a trade at a worse price, but we are gone
    });
    EXPECT_EQ(p.front.end, TestOrder::End::Emptied);
    EXPECT_EQ(p.back.end, TestOrder::End::Emptied);
}
TEST(QueueStudy, WhenATradeEmptiesTheQueueWeWaitOn) {
    const Pair p = study([](Tape& t, bool buy, double px) {
        add(t, buy, 3, 100, px - (buy ? 0.01 : -0.01));
        t.at(30).trade(buy ? 2 : 1, 300);  // exactly the 300 ahead of the back order
        t.at(40).cancel(3, 10);            // a cancel at a worse price is not our problem
        t.at(50).trade(3, 90);             // now the market trades at a worse price
    });
    EXPECT_EQ(p.front.end, TestOrder::End::Filled);
    EXPECT_EQ(p.back.end, TestOrder::End::Filled);
}
TEST(QueueStudy, FrontNeverFillsLessThanBack) {
    QueueStudyConfig c;
    c.from = (9 * 60 + 31) * 60 * kNanos;
    c.to = (9 * 60 + 38) * 60 * kNanos;
    c.orders = 2'000;
    double back = 0, front = 0;
    QueueStudy s(c, 1U << 14);
    for (const Event& e : made_up(4, 10)) s.on_event(e);
    s.finish();
    ASSERT_GT(s.orders().size(), 3'900U);
    for (const TestOrder& o : s.orders())
        (o.front ? front : back) += o.end == TestOrder::End::Filled;
    EXPECT_GT(back, 200);
    EXPECT_GT(front, back);
    const QueueInputs& in = s.inputs();
    EXPECT_NEAR(in.minutes, 7, 1e-9);
    EXPECT_GT(in.trade_sizes.size(), 50U);
    EXPECT_GT(in.cancel_fractions.size(), 50U);
    EXPECT_GT(in.jumps_away.size(), 50U);
    EXPECT_NEAR(static_cast<double>(in.minute_moves.size()), 7, 1);
    for (const double f : in.cancel_fractions) ASSERT_TRUE(f > 0 && f < 1);
}

// ------------------------------------------------------------- the formula

QueueModelInputs example() {
    QueueModelInputs in;
    in.trades = 2;
    in.jumps = 0.5;
    in.p_away = 0.4;
    in.jump_away = 1.2;
    in.size = SizeLaw::lognormal(6, 1);
    return in;
}
TEST(QueueModel, AgreesWithTheClosedFormWithoutCancels) {
    // The paper's Theorem 3: exponential trade sizes with mean 1/theta, no cancels.
    QueueModelInputs in = example();
    const double theta = 0.002, half = in.trades / 2, p = in.p_away;
    in.size = {[=](double x) { return 1 - std::exp(-theta * x); },
               [=](double x) { return (1 - std::exp(-theta * x) * (1 + theta * x)) / theta; },
               1 / theta};
    const QueueModel m(in, 5'000);
    const double b = in.jumps * theta / (in.jumps + half);
    for (const double q : {0.0, 100.0, 700.0, 3'000.0})
        EXPECT_NEAR(m.fill_chance(q), p + (1 - p) * half / (half + in.jumps) * std::exp(-b * q),
                    1e-4);
    // Far back only jumps matter: filled with chance p, and the price has moved 1.2 then.
    const QueueModel deep(in, 50'000);
    EXPECT_NEAR(deep.fill_chance(50'000), p, 1e-4);
    EXPECT_NEAR(deep.adverse_selection(50'000), 1.2, 1e-3);
}
TEST(QueueModel, AgreesWithPlayingItOut) {
    // Plays the three kinds of events with random numbers. Large impact, so that a wrong
    // sign in that term would show.
    QueueModelInputs in = example();
    in.cancels = 3;
    in.impact = 2e-4;
    in.kept = {0.95, 0.5, 0.0};
    const QueueModel m(in, 4'000, 4'000);
    std::mt19937_64 rng(21);
    std::uniform_real_distribution<double> u;
    std::lognormal_distribution<double> size(6, 1);
    const double all = in.trades + in.cancels + in.jumps, premium = 0.8;
    for (const double start : {0.0, 500.0, 4'000.0}) {
        Moments value, filled;
        for (int i = 0; i < 200'000; ++i) {
            double q = start, left = premium;  // left: what a fill is worth right now
            for (;;) {
                const double x = u(rng) * all;
                if (x < in.trades) {
                    const double s = size(rng);
                    const bool buy = x < in.trades / 2;
                    left -= (buy ? 1 : -1) * in.impact * s;
                    if (!buy || s < q) {
                        if (buy) q -= s;
                        continue;
                    }
                    value.add(left), filled.add(1);
                } else if (x < in.trades + in.cancels) {
                    q *= in.kept[rng() % in.kept.size()];
                    continue;
                } else if (u(rng) < in.p_away) {
                    value.add(left - in.jump_away), filled.add(1);
                } else {
                    value.add(0), filled.add(0);
                }
                break;
            }
        }
        const double se = 4 / std::sqrt(200'000.0);
        EXPECT_NEAR(m.fill_chance(start), filled.mean, se * filled.sd()) << start;
        EXPECT_NEAR(m.value(start, premium), value.mean, se * value.sd() + 2e-3) << start;
    }
}
TEST(QueueModel, FrontOfTheQueueMatchesThePaper) {
    // Averages of the paper's Table 1 for BAC. Its Table 3 gives 0.36 ticks for the front.
    QueueModelInputs in;
    in.trades = 1.46;
    in.jumps = 0.75;
    in.jump_away = 0.93;
    in.impact = 7.7e-7;
    in.size = SizeLaw::lognormal(6.9, 1.3);
    EXPECT_NEAR(QueueModel(in, 1'000, 10).value(0, 0.8), 0.36, 0.005);
}
}  // namespace
