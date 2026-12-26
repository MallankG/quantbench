// Automatic differentiation against the formula, against nudging, and by hand.
#include <gtest/gtest.h>

#include "qb/pricer/monte_carlo.hpp"

namespace {
using namespace qb;

TEST(Tape, EveryOperationHasTheRightSlope) {
    const auto slopes = [](auto f, double x, double y) {
        Tape tape;
        const Var a = tape.input(x), b = tape.input(y);
        const std::size_t inputs = tape.mark();
        tape.sweep(f(a, b), inputs);
        return std::pair{tape.slope(a), tape.slope(b)};
    };
    const auto expect = [&](auto f, double x, double y) {
        const double h = 1e-6;
        const auto at = [&](double p, double q) { return f(Var{p}, Var{q}).value; };
        const auto [da, db] = slopes(f, x, y);
        EXPECT_NEAR(da, (at(x + h, y) - at(x - h, y)) / (2 * h), 1e-8);
        EXPECT_NEAR(db, (at(x, y + h) - at(x, y - h)) / (2 * h), 1e-8);
    };
    expect([](Var a, Var b) { return a + b; }, 1.3, 0.7);
    expect([](Var a, Var b) { return a - b; }, 1.3, 0.7);
    expect([](Var a, Var b) { return -a * b; }, 1.3, 0.7);
    expect([](Var a, Var b) { return a / b; }, 1.3, 0.7);
    expect([](Var a, Var b) { return exp(a) + log(b); }, 1.3, 0.7);
    expect([](Var a, Var b) { return sqrt(a) * erfc(b); }, 1.3, 0.7);
    expect([](Var a, Var b) { return positive_part(a - b) + positive_part(b - a); }, 1.3, 0.7);
    expect([](Var a, Var b) { return 2 * a * a * a - 3 / b + 1; }, 1.3, 0.7);
    expect([](Var a, Var) { return a; }, 1.3, 0.7);
    expect([](Var, Var) { return Var{4.0}; }, 1.3, 0.7);
}

TEST(Tape, SharedStepsAddUpOverRewinds) {
    // f = sum over k of k * exp(x * y). The shared part x * y is recorded once.
    Tape tape;
    const Var x = tape.input(0.3), y = tape.input(0.5);
    const std::size_t inputs = tape.mark();
    const Var product = x * y;
    const std::size_t shared = tape.mark();
    for (int k = 1; k <= 10; ++k) {
        tape.sweep(k * exp(product), shared);
        ASSERT_EQ(tape.mark(), shared);  // memory does not grow
    }
    tape.sweep(inputs);
    EXPECT_NEAR(tape.slope(x), 55 * 0.5 * std::exp(0.15), 1e-13);
    EXPECT_NEAR(tape.slope(y), 55 * 0.3 * std::exp(0.15), 1e-13);
}

TEST(AutoGreeks, FormulaGreeksInOneWalk) {
    Random r(1);
    for (int i = 0; i < 5'000; ++i) {
        const OptionSpec o{r.uniform() < 0.5 ? OptionType::Put : OptionType::Call,
                           ExerciseStyle::European,
                           100,
                           70 + 60 * r.uniform(),
                           0.1 * r.uniform(),
                           0.1 * r.uniform(),
                           0.05 + 0.5 * r.uniform(),
                           0.05 + 2 * r.uniform()};
        const Greeks a = ad_greeks(o), g = bs_greeks(o);
        ASSERT_NEAR(a.delta, g.delta, 1e-12);
        ASSERT_NEAR(a.gamma, g.gamma, 1e-12);
        ASSERT_NEAR(a.vega, g.vega, 1e-10);
        ASSERT_NEAR(a.theta, g.theta, 1e-10);
    }
}

TEST(AutoGreeks, SimulationMatchesTheFormulaWithinItsError) {
    for (const auto type : {OptionType::Put, OptionType::Call}) {
        const OptionSpec o{type, ExerciseStyle::European, 100, 95, 0.05, 0.02, 0.3, 0.5};
        const McGreeks m = mc_greeks(o, 1, 400'000, 11);
        const Greeks g = bs_greeks(o);
        EXPECT_NEAR(m.price, bs_price(o), 0.05);
        EXPECT_NEAR(m.value.delta, g.delta, 4 * m.std_error.delta);
        EXPECT_NEAR(m.value.gamma, g.gamma, 4 * m.std_error.gamma);
        EXPECT_NEAR(m.value.vega, g.vega, 4 * m.std_error.vega);
        EXPECT_NEAR(m.value.theta, g.theta, 4 * m.std_error.theta);
        EXPECT_LT(m.std_error.delta, 1e-3);
        EXPECT_LT(m.std_error.gamma, 1e-3 * 0.2);
        EXPECT_LT(m.std_error.vega, 0.2);
    }
}

// On the same random draws, nudging and the tape must give the same slopes. They
// differ only where a nudge pushes a path over the strike.
TEST(AutoGreeks, SamePathsSameSlopesAsNudging) {
    const OptionSpec o{OptionType::Call, ExerciseStyle::European, 100, 100, 0.05, 0.01, 0.3, 1};
    constexpr std::uint64_t kPaths = 64'000;
    const McGreeks tape = mc_greeks(o, 12, kPaths, 4);
    const auto slope = [&](double OptionSpec::*field, double h) {
        OptionSpec up = o, down = o;
        up.*field += h;
        down.*field -= h;
        return (mc_greeks(up, 12, kPaths, 4).price - mc_greeks(down, 12, kPaths, 4).price) /
               (2 * h);
    };
    EXPECT_NEAR(tape.value.delta, slope(&OptionSpec::spot, 1e-3), 1e-5);
    EXPECT_NEAR(tape.value.vega, slope(&OptionSpec::vol, 1e-5), 1e-3);
    EXPECT_NEAR(tape.value.theta, -slope(&OptionSpec::years, 1e-5), 1e-3);
    EXPECT_NEAR(tape.rho, slope(&OptionSpec::rate, 1e-5), 1e-3);
    EXPECT_TRUE(std::isnan(tape.value.gamma));  // not offered for path-dependent payoffs
    const auto plain = mc_asian(o, 12, 400'000, 8);
    EXPECT_NEAR(tape.price, plain.price, 0.15);
}
}  // namespace
