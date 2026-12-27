// The tree and the grid: published prices, speed of convergence, early use.
#include <gtest/gtest.h>

#include <array>

#include "qb/pricer/implied_vol.hpp"
#include "qb/pricer/random.hpp"

namespace {
using namespace qb;

const std::array kSpots = {90.0, 100.0, 110.0};
OptionSpec benchop(OptionType type, ExerciseStyle style, double spot) {
    return {type, style, spot, 100, 0.03, 0, 0.15, 1};
}
// From QuantLib 1.44's high-precision engine (scripts/check_quantlib.py). Our own grid
// of 4,800 prices by 2,400 times gives the same to 2e-8.
const std::array kFinePut = {10.726541634, 4.820643787, 1.828225104};

// Largest error over the three stock prices.
template <class F>
double worst_error(OptionType type, ExerciseStyle style, F&& price) {
    double worst = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const OptionSpec o = benchop(type, style, kSpots[i]);
        const double truth = o.american() ? kFinePut[i] : bs_price(o);
        worst = std::max(worst, std::abs(price(o) - truth));
    }
    return worst;
}

// BENCHOP (2015), problem 1b. Its references are 2e-5 to 6e-5 below ours, which
// is inside the 1e-4 relative error that BENCHOP asks for.
TEST(American, BenchopPut) {
    const std::array published = {10.726486710094511, 4.820608184813253, 1.828207584020458};
    for (std::size_t i = 0; i < 3; ++i) {
        const OptionSpec o = benchop(OptionType::Put, ExerciseStyle::American, kSpots[i]);
        const double grid = refined_grid_price(o, {1'600, 800}).price;
        EXPECT_NEAR(grid, kFinePut[i], 2e-7);
        EXPECT_NEAR(grid, published[i], 1e-5 * published[i]);
        EXPECT_NEAR(tree_price(o, 4'001).price, published[i], 1e-4 * published[i]);
    }
}
TEST(American, BenchopHardPutIsWorthUsingNow) {
    for (const double spot : {97.0, 98.0, 99.0}) {
        const OptionSpec o{OptionType::Put, ExerciseStyle::American, spot, 100, 0.1, 0, 0.01, 0.25};
        EXPECT_NEAR(PriceGrid(o, {400, 200}).at(spot).price, 100 - spot, 1e-10);
        EXPECT_NEAR(tree_price(o, 501).price, 100 - spot, 1e-10);
    }
}

// Longstaff and Schwartz (2001), Table 1: the option can be used 50 times a year.
TEST(American, LongstaffSchwartzTable) {
    struct Row {
        double spot, vol, years, price;
    };
    const Row rows[] = {
        {36, .2, 1, 4.478}, {36, .2, 2, 4.840}, {36, .4, 1, 7.101}, {36, .4, 2, 8.508},
        {38, .2, 1, 3.250}, {38, .2, 2, 3.745}, {38, .4, 1, 6.148}, {38, .4, 2, 7.670},
        {40, .2, 1, 2.314}, {40, .2, 2, 2.885}, {40, .4, 1, 5.312}, {40, .4, 2, 6.920},
        {42, .2, 1, 1.617}, {42, .2, 2, 2.212}, {42, .4, 1, 4.582}, {42, .4, 2, 6.248},
        {44, .2, 1, 1.110}, {44, .2, 2, 1.690}, {44, .4, 1, 3.948}, {44, .4, 2, 5.647}};
    for (const Row& x : rows) {
        const OptionSpec o{OptionType::Put, ExerciseStyle::American, x.spot, 40, 0.06, 0, x.vol,
                           x.years};
        const int dates = static_cast<int>(50 * x.years);
        const double fifty = PriceGrid(o, {800, 400, dates}).at(x.spot).price;
        const double always = PriceGrid(o, {800, 400}).at(x.spot).price;
        EXPECT_NEAR(fifty, x.price, 0.01);
        EXPECT_NEAR(always, x.price, 0.01);
        EXPECT_NEAR(tree_price(o, 2'001).price, always, 1e-3);
        EXPECT_GT(always, fifty);  // more chances are worth more
    }
}

// Doubling the work must cut the error by the factor that theory promises.
TEST(Convergence, GridIsSecondOrder) {
    for (const auto style : {ExerciseStyle::European, ExerciseStyle::American}) {
        const auto type = style == ExerciseStyle::American ? OptionType::Put : OptionType::Call;
        double before = 0;
        for (const int n : {100, 200, 400, 800}) {
            const double error = worst_error(type, style, [&](const OptionSpec& o) {
                return PriceGrid(o, {n, n / 2}).at(o.spot).price;
            });
            if (before > 0) {
                EXPECT_GT(before / error, 3.4) << n;
                EXPECT_LT(before / error, 4.9) << n;
            }
            before = error;
        }
        EXPECT_LT(before, 1e-4);
    }
}
TEST(Convergence, LeisenReimerIsSecondOrderForEuropean) {
    double before = 0;
    for (const int n : {51, 101, 201, 401, 801}) {
        const double error =
            worst_error(OptionType::Call, ExerciseStyle::European,
                        [&](const OptionSpec& o) { return tree_price(o, n).price; });
        if (before > 0) {
            EXPECT_GT(before / error, 3.5) << n;
        }
        before = error;
    }
    EXPECT_LT(before, 1e-6);
}
TEST(Convergence, TreesAreFirstOrderForAmerican) {
    for (const auto kind : {TreeKind::Crr, TreeKind::LeisenReimer})
        for (const int n : {100, 400, 1'600, 3'200})
            EXPECT_LT(
                worst_error(OptionType::Put, ExerciseStyle::American,
                            [&](const OptionSpec& o) { return tree_price(o, n, kind).price; }),
                1.6 / n)
                << n;
}

TEST(Grid, GreeksMatchTheFormulaEverywhereNearTheStrike) {
    for (const auto type : {OptionType::Put, OptionType::Call}) {
        const OptionSpec o{type, ExerciseStyle::European, 100, 100, 0.04, 0.02, 0.25, 0.75};
        const PriceGrid grid(o, {800, 200});  // the shape price_all() uses
        for (double spot = 70; spot <= 130; spot += 0.7) {
            OptionSpec here = o;
            here.spot = spot;
            const Greeks g = bs_greeks(here);
            const PricePoint p = grid.at(spot);
            ASSERT_NEAR(p.price, bs_price(here), 3e-4) << spot;
            ASSERT_NEAR(p.delta, g.delta, 3e-5) << spot;
            ASSERT_NEAR(p.gamma, g.gamma, 3e-5) << spot;  // fails if the corner rings
            ASSERT_NEAR(p.theta, g.theta, 3e-3) << spot;
        }
    }
}

// Pricing by early use only ever adds value, and a call without a dividend should
// never be used early.
TEST(American, EarlyUseRules) {
    Random r(5);
    for (int i = 0; i < 300; ++i) {
        OptionSpec o{r.uniform() < 0.5 ? OptionType::Put : OptionType::Call,
                     ExerciseStyle::American,
                     100,
                     60 + 80 * r.uniform(),
                     0.1 * r.uniform(),
                     0.1 * r.uniform(),
                     0.1 + 0.5 * r.uniform(),
                     0.1 + 2 * r.uniform()};
        if (i % 5 == 0) o.dividend = 0;
        if (i % 7 == 0) o.rate = 0;
        OptionSpec european = o;
        european.style = ExerciseStyle::European;
        const PricePoint grid = PriceGrid(o, {400, 100}).at(o.spot);
        const PricePoint tree = tree_price(o, 1'001);
        ASSERT_NEAR(grid.price, tree.price, 0.02);
        ASSERT_NEAR(grid.delta, tree.delta, 0.01);
        ASSERT_GE(grid.price, o.payoff(o.spot));
        ASSERT_GE(grid.price, bs_price(european) - 5e-3);
        ASSERT_LE(grid.price, highest_price(o));
        if ((o.type == OptionType::Call && o.dividend == 0) ||
            (o.type == OptionType::Put && o.rate == 0)) {
            ASSERT_NEAR(grid.price, bs_price(european), 5e-3);
        }
    }
}

// The grid turns a call into a put with stock and cash swapped. The tree does not,
// so it can check the swap: both for the rule itself and for the grid's Greeks.
TEST(American, CallsAreMirroredPuts) {
    const OptionSpec call{OptionType::Call, ExerciseStyle::American, 95, 100, 0.03, 0.07, 0.3, 1.5};
    const OptionSpec put{OptionType::Put, ExerciseStyle::American, 100, 95, 0.07, 0.03, 0.3, 1.5};
    const PricePoint tree = tree_price(call, 4'001), grid = PriceGrid(call, {800, 400}).at(95);
    EXPECT_NEAR(tree.price, tree_price(put, 4'001).price, 5e-4);
    EXPECT_NEAR(tree.price, grid.price, 1e-3);
    EXPECT_NEAR(tree.delta, grid.delta, 1e-3);
    EXPECT_NEAR(tree.gamma, grid.gamma, 1e-3);
    EXPECT_NEAR(tree.theta, grid.theta, 3e-2);
}

// Corners of what validate() allows. Both methods must stay between the limits no
// price can cross, and near the formula where the formula applies.
TEST(Lattice, SurvivesExtremeInputs) {
    for (const auto type : {OptionType::Put, OptionType::Call})
        for (const auto style : {ExerciseStyle::European, ExerciseStyle::American})
            for (const double strike : {1.0, 50.0, 100.0, 200.0, 10'000.0})
                for (const double vol : {kMinVol, 0.2, kMaxVol})
                    for (const double years : {1e-4, 1.0, 10.0})
                        for (const double rate : {0.0, 0.5})
                            for (const double dividend : {0.0, 0.5}) {
                                const OptionSpec o{type, style,    100, strike,
                                                   rate, dividend, vol, years};
                                ASSERT_NO_THROW(validate(o));
                                const double slack = 5e-3 * std::max(100.0, strike);
                                for (const double p : {tree_price(o, 501).price,
                                                       PriceGrid(o, {500, 125}).at(100).price}) {
                                    ASSERT_TRUE(std::isfinite(p));
                                    ASSERT_GE(p, 0);
                                    ASSERT_GE(p, zero_vol_price(o) - slack)
                                        << strike << " " << vol << " " << years;
                                    ASSERT_LE(p, highest_price(o) + slack)
                                        << strike << " " << vol << " " << years;
                                    if (!o.american()) {
                                        ASSERT_NEAR(p, bs_price(o), slack)
                                            << strike << " " << vol << " " << years;
                                    }
                                }
                            }
}

TEST(Tree, GreeksOfACertainFate) {
    for (const auto type : {OptionType::Put, OptionType::Call})
        for (const auto style : {ExerciseStyle::European, ExerciseStyle::American})
            for (const double strike : {80.0, 90.0, 110.0, 120.0}) {
                const OptionSpec o{type, style, 100, strike, 0, 0, 0.01, 0.01};
                const PricePoint p = tree_price(o, 501);
                EXPECT_EQ(p.delta, o.payoff(100) > 0 ? o.sign() : 0) << strike;
                EXPECT_EQ(p.gamma, 0) << strike;
                EXPECT_EQ(p.theta, 0) << strike;
            }
}
// Between "random" and "certain" the nodes come so close that rounding rules.
TEST(Tree, DeltaStaysRightOnTheWayToCertainty) {
    for (const auto type : {OptionType::Put, OptionType::Call})
        for (double deviations = -30; deviations <= 30; deviations += 0.25) {
            OptionSpec o{type, ExerciseStyle::European, 100, 100, 0.03, 0.08, 0.02, 0.5};
            o.strike = 100 * std::exp((o.rate - o.dividend) * o.years +
                                      deviations * o.vol * std::sqrt(o.years));
            EXPECT_NEAR(tree_price(o, 501).delta, bs_delta(o), 0.005) << deviations;
        }
}

TEST(Tree, CrrRefusesTooFewStepsInsteadOfBadChances) {
    const OptionSpec o{OptionType::Put, ExerciseStyle::European, 100, 100, 0.1, 0, 0.01, 1};
    EXPECT_THROW(tree_price(o, 50, TreeKind::Crr), PricerError);
    EXPECT_NEAR(tree_price(o, 2'000, TreeKind::Crr).price, bs_price(o), 1e-6);
}
}  // namespace
