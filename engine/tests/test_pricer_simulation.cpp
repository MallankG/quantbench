// Monte Carlo and Longstaff-Schwartz: right on average, and honest about their
// own error. All seeds are fixed, so a pass today is a pass tomorrow.
#include <gtest/gtest.h>

#include "qb/pricer/grid.hpp"
#include "qb/pricer/longstaff_schwartz.hpp"
#include "qb/pricer/monte_carlo.hpp"

namespace {
using namespace qb;

const OptionSpec kCall{OptionType::Call, ExerciseStyle::European, 100, 105, 0.03, 0.01, 0.25, 1};
const OptionSpec kPaperPut{OptionType::Put, ExerciseStyle::American, 36, 40, 0.06, 0, 0.2, 1};

// How often the truth is inside "price +- 1.96 standard errors". It should be 95%.
// With 400 tries, luck alone moves that by about 1.1 points either way, so the
// test allows three times as much.
template <class F>
void expect_honest_error(double truth, F&& simulate) {
    constexpr int kTries = 400;
    int inside = 0;
    double sum = 0, claimed = 0;
    for (int seed = 0; seed < kTries; ++seed) {
        const McPrice p = simulate(static_cast<std::uint64_t>(seed));
        inside += std::abs(p.price - truth) <= 1.96 * p.std_error;
        sum += p.price;
        claimed += p.std_error;
    }
    EXPECT_GT(inside, 0.915 * kTries);
    EXPECT_LT(inside, 0.985 * kTries);
    // The average over all tries has a 20 times smaller error.
    EXPECT_NEAR(sum / kTries, truth, 4 * claimed / kTries / 20);
}

TEST(Random, NormalDrawsHaveTheRightShape) {
    Random r(9);
    constexpr int kDraws = 2'000'000;
    double m1 = 0, m2 = 0, m3 = 0, m4 = 0;
    int far = 0;
    for (int i = 0; i < kDraws; ++i) {
        const double z = r.normal(), q = z * z;
        m1 += z;
        m2 += q;
        m3 += q * z;
        m4 += q * q;
        far += z > 3;
    }
    EXPECT_NEAR(m1 / kDraws, 0, 0.003);
    EXPECT_NEAR(m2 / kDraws, 1, 0.004);
    EXPECT_NEAR(m3 / kDraws, 0, 0.012);
    EXPECT_NEAR(m4 / kDraws, 3, 0.03);
    EXPECT_NEAR(far / static_cast<double>(kDraws), norm_cdf(-3.0), 1.1e-4);
}

TEST(MonteCarlo, ErrorRangeIsHonest) {
    expect_honest_error(bs_price(kCall), [](auto seed) { return mc_european(kCall, 4'000, seed); });
}
TEST(MonteCarlo, ErrorRangeIsHonestWithoutTheControl) {
    expect_honest_error(bs_price(kCall),
                        [](auto seed) { return mc_european(kCall, 4'000, seed, false); });
}
// At 300% volatility for a year nearly all of a stock's average value sits in paths that
// are almost never drawn.
TEST(MonteCarlo, ErrorRangeIsHonestWhenTheStockIsWild) {
    for (const auto type : {OptionType::Put, OptionType::Call})
        for (const double years : {1.0, 2.0}) {
            OptionSpec o = kCall;
            o.type = type;
            o.vol = 3;
            o.years = years;
            expect_honest_error(bs_price(o), [&](auto s) { return mc_european(o, 20'000, s); });
        }
}
TEST(MonteCarlo, GeometricAsianMatchesItsFormula) {
    for (const auto type : {OptionType::Put, OptionType::Call}) {
        OptionSpec o = kCall;
        o.type = type;
        expect_honest_error(geometric_asian_price(o, 12), [&](auto seed) {
            return mc_asian(o, 12, 2'000, seed, Average::Geometric);
        });
    }
}
TEST(MonteCarlo, OneAsianDateIsAPlainOption) {
    EXPECT_NEAR(geometric_asian_price(kCall, 1), bs_price(kCall), 1e-12);
}
TEST(MonteCarlo, ControlVariatesHelpAndDoNotMoveTheAnswer) {
    const auto with = mc_european(kCall, 200'000, 3),
               without = mc_european(kCall, 200'000, 3, false);
    EXPECT_LT(with.std_error, 0.5 * without.std_error);
    EXPECT_NEAR(with.price, without.price, 4 * without.std_error);
    const auto a = mc_asian(kCall, 12, 200'000, 3);
    const auto b = mc_asian(kCall, 12, 200'000, 3, Average::Arithmetic, false);
    EXPECT_LT(a.std_error, 0.1 * b.std_error);
    EXPECT_NEAR(a.price, b.price, 4 * b.std_error);
    EXPECT_GT(a.price, geometric_asian_price(kCall, 12));  // an arithmetic average is never lower
}
TEST(MonteCarlo, SameSeedSameAnswer) {
    EXPECT_EQ(mc_european(kCall, 10'000, 5).price, mc_european(kCall, 10'000, 5).price);
    EXPECT_NE(mc_european(kCall, 10'000, 5).price, mc_european(kCall, 10'000, 6).price);
    EXPECT_EQ(longstaff_schwartz(kPaperPut, 2'000, 50, 5).price,
              longstaff_schwartz(kPaperPut, 2'000, 50, 5).price);
}

// Against the simple textbook way: normal equations on well-spread data.
TEST(LeastSquares, FindsTheWeightsThatMadeTheData) {
    Random r(1);
    LeastSquares<4> fit;
    const std::array<double, 4> truth = {0.5, -2, 3, 0.25};
    for (int i = 0; i < 1'000; ++i) {
        const double x = 0.5 + 0.5 * r.uniform();
        const auto b = laguerre_basis(x);
        fit.add(b, truth[0] * b[0] + truth[1] * b[1] + truth[2] * b[2] + truth[3] * b[3]);
    }
    const auto w = fit.solve();
    for (std::size_t j = 0; j < 4; ++j) EXPECT_NEAR(w[j], truth[j], 1e-8);
}
TEST(LeastSquares, NoiseIsLeftAtRightAnglesToEveryCurve) {
    // The definition of a best fit: what is left over has no slope along any curve.
    Random r(2);
    std::vector<std::array<double, 4>> rows;
    std::vector<double> y;
    LeastSquares<4> fit;
    for (int i = 0; i < 777; ++i) {
        rows.push_back(laguerre_basis(0.3 + 0.7 * r.uniform()));
        y.push_back(r.normal());
        fit.add(rows.back(), y.back());
    }
    const auto w = fit.solve();
    for (std::size_t j = 0; j < 4; ++j) {
        double dot = 0;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            double left = y[i];
            for (std::size_t k = 0; k < 4; ++k) left -= w[k] * rows[i][k];
            dot += left * rows[i][j];
        }
        EXPECT_NEAR(dot, 0, 1e-8);
    }
}
TEST(LeastSquares, TooFewOrEqualRowsStillGiveAUsableFit) {
    LeastSquares<4> none;
    for (const double w : none.solve()) EXPECT_EQ(w, 0);
    for (const int copies : {1, 3, 500}) {
        LeastSquares<4> fit;
        const auto b = laguerre_basis(0.9);
        for (int i = 0; i < copies; ++i) fit.add(b, 7);
        const auto w = fit.solve();
        EXPECT_NEAR(w[0] * b[0] + w[1] * b[1] + w[2] * b[2] + w[3] * b[3], 7, 1e-9) << copies;
    }
}

// The paper's setting. Truth is a grid with the same 50 dates.
TEST(LongstaffSchwartz, CloseToTheGridAndNotAboveIt) {
    for (const double vol : {0.2, 0.4}) {
        OptionSpec o = kPaperPut;
        o.vol = vol;
        const double truth = PriceGrid(o, {800, 400, 50}).at(o.spot).price;
        double sum = 0, claimed = 0;
        constexpr int kSeeds = 12;
        for (std::uint64_t seed = 0; seed < kSeeds; ++seed) {
            const auto p = longstaff_schwartz(o, 40'000, 50, seed);
            EXPECT_NEAR(p.price, truth, 0.03 + 4 * p.std_error);
            sum += p.price;
            claimed += p.std_error;
        }
        const double average = sum / kSeeds, error = claimed / kSeeds / std::sqrt(kSeeds);
        EXPECT_LT(average, truth + 3 * error);  // an imperfect rule cannot beat the best one
        EXPECT_GT(average, truth - 0.02);
    }
}
TEST(LongstaffSchwartz, DeltaAndVegaMatchTheGrid) {
    const auto p = longstaff_schwartz(kPaperPut, 100'000, 50, 1);
    const PricePoint g = PriceGrid(kPaperPut, {800, 400, 50}).at(kPaperPut.spot);
    OptionSpec up = kPaperPut, down = kPaperPut;
    up.vol += 0.002;
    down.vol -= 0.002;
    const double vega = (PriceGrid(up, {800, 400, 50}).at(36).price -
                         PriceGrid(down, {800, 400, 50}).at(36).price) /
                        0.004;
    EXPECT_NEAR(p.delta, g.delta, 0.02);
    EXPECT_NEAR(p.vega, vega, 0.05 * vega);
}
TEST(LongstaffSchwartz, CallsAreAsCloseAsPuts) {
    for (const double vol : {0.2, 0.6, 1.0, 2.0}) {
        const OptionSpec o{OptionType::Call, ExerciseStyle::American, 100, 90, 0.05, 0.1, vol, 1};
        const auto p = longstaff_schwartz(o, 50'000, 50, 1);
        const PricePoint g = PriceGrid(o, {800, 400, 50}).at(o.spot);
        EXPECT_NEAR(p.price, g.price, 0.005 * g.price + 4 * p.std_error) << vol;
        EXPECT_NEAR(p.delta, g.delta, 0.02) << vol;
    }
}
TEST(LongstaffSchwartz, UsesADeepOptionAtOnce) {
    OptionSpec o = kPaperPut;
    o.spot = 20;
    const auto p = longstaff_schwartz(o, 2'000, 50, 1);
    EXPECT_EQ(p.price, 20);
    EXPECT_EQ(p.std_error, 0);
    EXPECT_EQ(p.delta, -1);
}
TEST(LongstaffSchwartz, WorthlessOptionIsWorthNothing) {
    OptionSpec o = kPaperPut;
    o.spot = 4'000;
    const auto p = longstaff_schwartz(o, 2'000, 50, 1);
    EXPECT_EQ(p.price, 0);
    EXPECT_EQ(p.delta, 0);
}
}  // namespace
