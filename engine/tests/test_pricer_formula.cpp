// The formula, its Greeks, implied volatility, and the published BENCHOP numbers.
#include <gtest/gtest.h>

#include "qb/pricer/implied_vol.hpp"
#include "qb/pricer/random.hpp"
#include "qb/pricer/tree.hpp"

namespace {
using namespace qb;

OptionSpec random_option(Random& r, ExerciseStyle style = ExerciseStyle::European) {
    OptionSpec o;
    o.type = r.uniform() < 0.5 ? OptionType::Put : OptionType::Call;
    o.style = style;
    o.spot = 100;
    o.strike = 100 * std::exp(1.2 * (r.uniform() - 0.5));
    o.rate = 0.1 * r.uniform();
    o.dividend = 0.08 * r.uniform();
    o.vol = 0.05 + 0.75 * r.uniform();
    o.years = 0.02 + 3 * r.uniform();
    return o;
}
OptionSpec benchop(double spot) {
    return {OptionType::Call, ExerciseStyle::European, spot, 100, 0.03, 0, 0.15, 1};
}

// BENCHOP (2015), problem 1a, first set of inputs.
TEST(BlackScholes, BenchopReferenceValues) {
    struct Row {
        double spot, price, delta, gamma, vega;
    };
    for (const Row& x :
         {Row{90, 2.758443856146076, 0.334542751969886, 0.026971755100040, 32.770682446548165},
          Row{100, 7.485087593912603, 0.608341880846395, 0.025609261020380, 38.413891530570481},
          Row{110, 14.702019669720769, 0.818694517094515, 0.015975258690289, 28.995094522875153}}) {
        const auto o = benchop(x.spot);
        const Greeks g = bs_greeks(o);
        EXPECT_NEAR(bs_price(o), x.price, 2e-14 * x.spot);
        EXPECT_NEAR(g.delta, x.delta, 1e-14);
        EXPECT_NEAR(g.gamma, x.gamma, 1e-14);
        EXPECT_NEAR(g.vega, x.vega, 1e-12);
    }
}
// The hard second set: almost no volatility, so everything happens at the strike.
TEST(BlackScholes, BenchopHardSet) {
    const double spots[] = {97, 98, 99};
    const double prices[] = {0.033913177006141, 0.512978189232598, 1.469203342553328};
    for (int i = 0; i < 3; ++i) {
        const OptionSpec o{
            OptionType::Call, ExerciseStyle::European, spots[i], 100, 0.1, 0, 0.01, 0.25};
        EXPECT_NEAR(bs_price(o), prices[i], 2e-14 * spots[i]);
    }
}

TEST(BlackScholes, PutCallParityToRounding) {
    Random r(1);
    for (int i = 0; i < 20'000; ++i) {
        OptionSpec o = random_option(r);
        o.type = OptionType::Call;
        const double call = bs_price(o);
        o.type = OptionType::Put;
        const double forward =
            o.spot * std::exp(-o.dividend * o.years) - o.strike * std::exp(-o.rate * o.years);
        ASSERT_NEAR(call - bs_price(o), forward, 1e-13 * std::max(o.spot, o.strike));
    }
}

TEST(BlackScholes, StaysInsideTheLimitsNoTraderCouldBeat) {
    Random r(2);
    for (int i = 0; i < 20'000; ++i) {
        OptionSpec o = random_option(r);
        const double p = bs_price(o), slack = 1e-13 * std::max(o.spot, o.strike);
        ASSERT_GE(p, zero_vol_price(o) - slack);
        ASSERT_LE(p, highest_price(o) + slack);
        OptionSpec more = o;
        more.vol *= 1.1;
        ASSERT_GE(bs_price(more), p - slack);
        more = o;
        more.strike *= 1.05;
        ASSERT_LE(o.sign() * bs_price(more), o.sign() * p + slack);
    }
}

TEST(BlackScholes, GreeksMatchSmallNudges) {
    Random r(3);
    for (int i = 0; i < 2'000; ++i) {
        OptionSpec o = random_option(r);
        o.vol = std::max(o.vol, 0.15);
        o.years = std::max(o.years, 0.2);
        const Greeks g = bs_greeks(o);
        const auto slope = [&](double OptionSpec::*field, double h) {
            OptionSpec a = o, b = o;
            a.*field += h;
            b.*field -= h;
            return (bs_price(a) - bs_price(b)) / (2 * h);
        };
        ASSERT_NEAR(g.delta, slope(&OptionSpec::spot, 1e-3), 1e-7);
        ASSERT_NEAR(g.vega, slope(&OptionSpec::vol, 1e-5), 1e-5);
        ASSERT_NEAR(g.theta, -slope(&OptionSpec::years, 1e-5), 1e-4);
        OptionSpec a = o, b = o;
        a.spot += 1e-2;
        b.spot -= 1e-2;
        ASSERT_NEAR(g.gamma, (bs_greeks(a).delta - bs_greeks(b).delta) / 2e-2, 1e-7);
        ASSERT_DOUBLE_EQ(g.delta, bs_delta(o));
        ASSERT_NEAR(g.theta, theta_from_equation(o, bs_price(o), g.delta, g.gamma), 1e-11);
    }
}

TEST(BlackScholes, OnTheEndDateOnlyThePayoffIsLeft) {
    OptionSpec o{OptionType::Put, ExerciseStyle::European, 90, 100, 0.05, 0, 0.2, 0};
    EXPECT_EQ(bs_price(o), 10);
    EXPECT_EQ(bs_delta(o), -1);
    o.spot = 110;
    EXPECT_EQ(bs_price(o), 0);
    EXPECT_EQ(bs_delta(o), 0);
    o.type = OptionType::Call;
    EXPECT_EQ(bs_delta(o), 1);
}

TEST(ImpliedVol, FindsTheVolThatMadeThePrice) {
    Random r(4);
    std::size_t steps = 0, worst = 0;
    int asked = 0;
    for (int i = 0; i < 20'000; ++i) {
        const OptionSpec o = random_option(r);
        const double price = bs_price(o), vega = bs_greeks(o).vega;
        // With almost no vega the price does not hold enough digits to say.
        if (vega < 1e-3) continue;
        const auto found = implied_vol(o, price);
        ASSERT_NEAR(found.vol, o.vol, 1e-13 * std::max(o.spot, o.strike) / vega + 1e-12);
        ASSERT_STREQ(found.iterations.front().step, "start");
        steps += found.iterations.size();
        worst = std::max(worst, found.iterations.size());
        ++asked;
    }
    EXPECT_GT(asked, 15'000);
    EXPECT_LT(static_cast<double>(steps) / asked, 7);
    EXPECT_LE(worst, 60U);
}

// Slopes that are zero, wrong or missing. The range must still close in.
TEST(ImpliedVol, HalvingTakesOverWhenTheSlopeIsUseless) {
    struct Value {
        double price, vega;
    };
    for (const double lie : {0.0, -1.0, 1e-12, std::nan("")}) {
        int halvings = 0;
        const double vol = solve_vol(
            0.7 * 0.7 * 0.7, 0.2, 1e-12, [&](double v) { return Value{v * v * v, lie}; },
            [&](const VolStep& s) { halvings += s.step[0] == 'b'; });
        EXPECT_NEAR(vol, 0.7, 1e-10) << lie;
        EXPECT_GT(halvings, 30) << lie;
    }
}

TEST(ImpliedVol, RefusesImpossiblePricesAndSaysWhy) {
    const auto code = [](const OptionSpec& o, double price) -> std::string {
        try {
            implied_vol(o, price);
        } catch (const PricerError& e) {
            EXPECT_GT(std::string(e.what()).size(), 20U);
            return e.code;
        }
        return "";
    };
    OptionSpec o{OptionType::Call, ExerciseStyle::European, 120, 100, 0.05, 0, 0.2, 1};
    EXPECT_EQ(code(o, 20), "price_too_low");  // above 120 - 100, but below 120 - 100 * exp(-0.05)
    EXPECT_EQ(code(o, -1), "price_too_low");
    EXPECT_EQ(code(o, 120), "price_too_high");
    EXPECT_EQ(code(o, 119), "price_too_high");  // possible, but only above 300% volatility
    EXPECT_EQ(code(o, std::nan("")), "bad_price");
    EXPECT_EQ(code(o, 26), "");
    o.type = OptionType::Put;
    o.style = ExerciseStyle::American;
    o.spot = 80;
    EXPECT_EQ(code(o, 20), "price_too_low");
    EXPECT_EQ(code(o, 100), "price_too_high");
    EXPECT_EQ(code(o, 20.5), "");
}

TEST(ImpliedVol, AmericanRoundTrip) {
    for (const auto type : {OptionType::Put, OptionType::Call})
        for (const double strike : {90.0, 100.0, 110.0}) {
            const OptionSpec o{type, ExerciseStyle::American, 100, strike, 0.05, 0.03, 0.25, 1};
            EXPECT_NEAR(implied_vol(o, tree_price(o, 2'001).price).vol, 0.25, 3e-5);
        }
}

TEST(ImpliedVol, LowestAmericanPriceCanSitBetweenTheEnds) {
    // The dividend comes off the stock early, the interest on the strike later.
    const OptionSpec o{OptionType::Call, ExerciseStyle::American, 100, 95, 0.2, 0.1, 0.2, 10};
    double best = 0;
    for (int i = 0; i <= 100'000; ++i) {
        const double t = 1e-4 * i;
        best = std::max(best, 100 * std::exp(-0.1 * t) - 95 * std::exp(-0.2 * t));
    }
    EXPECT_NEAR(zero_vol_price(o), best, 1e-6);
    EXPECT_GT(best, 5.1);
}

TEST(Validate, RefusesWhatTheMethodsCannotHandle) {
    const OptionSpec good;
    EXPECT_NO_THROW(validate(good));
    const double nan = std::nan(""), inf = std::numeric_limits<double>::infinity();
    const auto refused = [&](double OptionSpec::*field, std::initializer_list<double> values) {
        for (const double v : values) {
            OptionSpec o = good;
            o.*field = v;
            EXPECT_THROW(validate(o), PricerError) << v;
        }
    };
    refused(&OptionSpec::spot, {0, -1, nan, inf, 1e8, 0.5});
    refused(&OptionSpec::strike, {0, -1, nan, inf, 1e8, 0.5});
    refused(&OptionSpec::vol, {0, -1, nan, inf, 4, 1e-4});
    refused(&OptionSpec::years, {0, -1, nan, inf, 11});
    refused(&OptionSpec::rate, {-0.01, nan, inf, 0.6});
    refused(&OptionSpec::dividend, {-0.01, nan, inf, 0.6});
}
}  // namespace
