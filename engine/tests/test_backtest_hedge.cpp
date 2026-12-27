// The hedging lab: by hand, against the known rule, and on a day whose volatility we know.
#include <gtest/gtest.h>

#include "backtest_tape.hpp"
#include "qb/backtest/hedge.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

TEST(Hedge, OneOptionByHand) {
    // No interest, one adjustment at the start, then the price goes from 100 to 104.
    OptionSpec o;
    o.type = OptionType::Call;
    o.strike = 100, o.vol = 0.2, o.years = 0.25;
    // d1 = 0.05, so delta = N(0.05) = 0.519939 and price = 100 * (2 * N(0.05) - 1) = 3.987761
    const HedgeOutcome h = hedge_once(o, {100, 104}, 0.01);
    EXPECT_NEAR(h.profit, 3.987761 + 0.519939 * 4 - 4, 1e-5);
    EXPECT_NEAR(h.cost, 2 * 0.519939 * 0.01, 1e-7);  // bought once, sold once
}
TEST(Hedge, InterestIsPaidOnTheLoan) {
    // A call far in the money is just the stock, bought with a loan. Any path: no profit.
    OptionSpec o;
    o.type = OptionType::Call;
    o.strike = 50, o.rate = 0.05, o.vol = 0.05, o.years = 1;
    EXPECT_NEAR(hedge_once(o, {100, 90, 120, 95}, 0).profit, 0, 1e-9);
}
TEST(Hedge, FourTimesAsManyTradesHalveTheError) {
    HedgeRequest r;
    r.rebalances = {21, 84};
    r.paths = 50'000;  // the settings of QuantLib's example
    const HedgeResult h = run_hedge(r);
    EXPECT_NEAR(h.option_price, 2.5121, 1e-3);  // S = K = 100, 20%, 5%, one month
    for (const HedgePoint& p : h.points) {
        EXPECT_NEAR(p.error / p.rule, 1, 0.05) << p.rebalances;
        EXPECT_NEAR(p.mean, 0, 4 * p.error / std::sqrt(50'000.0));  // sold at the fair price
        EXPECT_EQ(p.cost, 0);
    }
    EXPECT_NEAR(h.points[0].error / h.points[1].error, 2, 0.08);
}
TEST(Hedge, CostsGrowWithTheNumberOfTrades) {
    HedgeRequest r;
    r.paths = 5'000;
    r.cost_per_share = 0.10;
    r.rebalances = {5, 20, 80, 320};
    const HedgeResult h = run_hedge(r);
    for (std::size_t i = 1; i < h.points.size(); ++i) {
        EXPECT_GT(h.points[i].cost, h.points[i - 1].cost);
        EXPECT_LT(h.points[i].error, h.points[i - 1].error);
    }
    // What is left after costs falls first, then rises again: there is a best number.
    EXPECT_LT(h.points[1].total, h.points[0].total);
    EXPECT_GT(h.points[3].total, h.points[2].total);
}
PriceDay random_day(double vol, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::normal_distribution<double> normal;
    PriceDay day;
    double price = 80;
    for (std::uint64_t s = 9 * 3600 + 1'800; s < 16 * 3600; ++s) {
        price *= std::exp(vol / std::sqrt(252 * 390 * 60.0) * normal(rng));
        day.push_back({s * kNanos, price});
    }
    return day;
}
// Results are in percent of the option's price. Of nothing there is no percentage.
TEST(Hedge, RefusesAnOptionThatIsWorthNothing) {
    HedgeRequest r;
    r.paths = 100;
    r.strike = 150;
    for (const double vol : {0.01, 0.2}) {
        r.vol = vol;
        EXPECT_THROW(run_hedge(r), BadRequest) << vol;
    }
}
// Interest makes this call certain to be used, so there is no risk and nothing to miss.
TEST(Hedge, WithoutRiskTheErrorIsZeroAndNotMissing) {
    HedgeRequest r;
    r.vol = 0.01;
    r.rate = 0.5;
    r.years = 0.1;
    r.paths = 100;
    r.rebalances = {2, 1'000};
    for (const HedgePoint& p : run_hedge(r).points) {
        EXPECT_NEAR(p.error, 0, 1e-9) << p.rebalances;  // also fails for "not a number"
        EXPECT_NEAR(p.total, 0, 1e-9) << p.rebalances;
    }
}
TEST(HedgeTape, FollowsTheRuleWhenPricesAreAsTheFormulaAssumes) {
    std::vector<PriceDay> days;
    std::vector<std::size_t> groups;
    for (std::uint64_t d = 0; d < 40; ++d) days.push_back(random_day(0.3, d)), groups.push_back(d);
    HedgeRequest r;
    r.tape = true;
    r.minutes = 30;
    r.rebalances = {4, 16};
    r.hindsight = true;  // the volatility is right, so only the number of trades matters
    const HedgeResult h = run_hedge(r, days, groups);
    EXPECT_EQ(h.options, 40U * 11);
    for (const HedgePoint& p : h.points) EXPECT_NEAR(p.error / p.rule, 1, 0.25) << p.rebalances;
    // A guessed volatility adds an error that no number of trades removes.
    r.hindsight = false;
    const HedgeResult guess = run_hedge(r, days, groups);
    EXPECT_GT(guess.points[1].error, h.points[1].error);
    EXPECT_GT(guess.points[1].error_se, 0);
}
TEST(HedgeTape, NeedsPricesAndSaysSo) {
    HedgeRequest r;
    r.tape = true;
    EXPECT_THROW(run_hedge(r), BadRequest);
    EXPECT_THROW(run_hedge(r, {PriceDay{}}), BadRequest);
}
TEST(HedgeTape, PricesAreNeverFromTheFuture) {
    const PriceDay day{{100, 10}, {200, 11}, {300, 12}};
    EXPECT_EQ(price_at(day, 99), 0);
    EXPECT_EQ(price_at(day, 100), 10);
    EXPECT_EQ(price_at(day, 299), 11);
    EXPECT_EQ(price_at(day, 1'000), 12);
    Tape t;
    t.at(1).buy(1, 100, 10.00);
    t.at(2).sell(2, 100, 10.02);
    t.at(3).cancel(2, 50);  // the size changes, the price does not
    t.at(4).sell(3, 100, 10.01);
    const PriceDay mids = mid_prices([&](auto&& f) {
        for (const Event& e : t.events) f(e);
    });
    ASSERT_EQ(mids.size(), 2U);
    EXPECT_DOUBLE_EQ(mids[0].price, 10.01);
    EXPECT_DOUBLE_EQ(mids[1].price, 10.005);
}
TEST(HedgeRequestTest, ChecksItsInput) {
    const auto ok = HedgeRequest::from_json(json::parse(
        R"({"source":"tape","day":"x","symbol":"y","rebalances":[1,10],"cost_per_share":0.01,"minutes":15})"));
    EXPECT_TRUE(ok.tape);
    EXPECT_EQ(ok.rebalances, (std::vector<int>{1, 10}));
    for (const char* bad :
         {"[]", R"({"source":"news"})", R"({"rebalances":[]})", R"({"rebalances":[0]})",
          R"({"rebalances":[1.5]})", R"({"rebalances":7})", R"({"paths":1})", R"({"vol":0})",
          R"({"hindsight":1})", R"({"strike":300})", R"({"nonsense":1})",
          R"({"paths":100000,"rebalances":[1000]})"})
        EXPECT_THROW(HedgeRequest::from_json(json::parse(bad)), BadRequest) << bad;
    HedgeRequest small;
    small.paths = 200;
    const json j = run_hedge(small).to_json();
    for (const char* key : {"rebalances", "error", "cost", "error_se"})
        EXPECT_TRUE(j["points"][0].contains(key));
    EXPECT_TRUE(j.contains("caveat"));
}
}  // namespace
