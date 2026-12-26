// The four-at-a-time code against the one-at-a-time code.
#include <gtest/gtest.h>

#include "qb/pricer/batch.hpp"
#include "qb/pricer/random.hpp"

namespace {
using namespace qb;

OptionBatch random_batch(std::size_t n, std::uint64_t seed) {
    Random r(seed);
    OptionBatch b;
    for (std::size_t i = 0; i < n; ++i) {
        const double spot = std::exp(12 * r.uniform() - 3);
        b.add({r.uniform() < 0.5 ? OptionType::Put : OptionType::Call, ExerciseStyle::European,
               spot, spot * std::exp(1.6 * (r.uniform() - 0.5)), 0.1 * r.uniform(),
               0.08 * r.uniform(), 0.02 + r.uniform(), 0.01 + 4 * r.uniform()});
    }
    return b;
}

TEST(Batch, PricesMatchTheScalarVersion) {
    const auto b = random_batch(200'003, 1);  // not a multiple of four
    std::vector<double> fast(b.size()), slow(b.size());
    price_batch(b, fast);
    price_batch_scalar(b, slow);
    for (std::size_t i = 0; i < b.size(); ++i) {
        ASSERT_NEAR(fast[i], slow[i], 2e-15 * std::max(b.spot[i], b.strike[i])) << i;
        if (i % 1'000 == 0) {
            ASSERT_DOUBLE_EQ(slow[i], bs_price(b.at(i)));
        }
    }
}
TEST(Batch, AnyLengthWorks) {
    for (std::size_t n = 0; n <= 9; ++n) {
        const auto b = random_batch(n, 2);
        std::vector<double> fast(n), vols(n);
        price_batch(b, fast);
        implied_vol_batch(b, fast, vols);
        for (std::size_t i = 0; i < n; ++i)
            ASSERT_NEAR(fast[i], bs_price(b.at(i)), 2e-15 * std::max(b.spot[i], b.strike[i]));
    }
}
TEST(Batch, ExtremeInputsStayFinite) {
    OptionBatch b;
    for (const auto type : {OptionType::Put, OptionType::Call})
        for (const double strike : {1.0, 100.0, 1e4})
            for (const double vol : {kMinVol, 0.3, kMaxVol})
                for (const double years : {1e-4, 1.0, 10.0})
                    for (const double rate : {0.0, 0.5})
                        b.add({type, ExerciseStyle::European, 100, strike, rate, 0.5 - rate, vol,
                               years});
    std::vector<double> fast(b.size()), slow(b.size());
    price_batch(b, fast);
    price_batch_scalar(b, slow);
    for (std::size_t i = 0; i < b.size(); ++i)
        ASSERT_NEAR(fast[i], slow[i], 1e-14 * std::max(b.spot[i], b.strike[i])) << i;
}

TEST(Batch, ImpliedVolMatchesTheScalarVersion) {
    const auto b = random_batch(40'001, 3);
    std::vector<double> price(b.size()), fast(b.size()), slow(b.size());
    price_batch_scalar(b, price);
    implied_vol_batch(b, price, fast);
    implied_vol_batch_scalar(b, price, slow);
    std::size_t answered = 0;
    for (std::size_t i = 0; i < b.size(); ++i) {
        const OptionSpec o = b.at(i);
        const double size = std::max(o.spot, o.strike), vega = bs_greeks(o).vega;
        // With no vega to speak of, rounding decides whether there is an answer.
        if (vega < 1e-6 * size) continue;
        ++answered;
        const double digits = 1e-14 * size / vega + 1e-12;
        ASSERT_NEAR(fast[i], o.vol, digits) << i;
        ASSERT_NEAR(slow[i], o.vol, digits) << i;
    }
    EXPECT_GT(answered, 30'000U);
}
TEST(Batch, ImpossiblePricesGiveNoNumber) {
    OptionBatch b;
    const OptionSpec o{OptionType::Call, ExerciseStyle::European, 120, 100, 0.05, 0, 0.2, 1};
    for (int i = 0; i < 8; ++i) b.add(o);
    const std::vector<double> price = {20,  120,          bs_price(o), -1,
                                       121, std::nan(""), 119.9,       bs_price(o)};
    std::vector<double> fast(8), slow(8);
    implied_vol_batch(b, price, fast);
    implied_vol_batch_scalar(b, price, slow);
    for (std::size_t i = 0; i < 8; ++i) {
        ASSERT_EQ(std::isnan(fast[i]), i != 2 && i != 7) << i;
        ASSERT_EQ(std::isnan(slow[i]), std::isnan(fast[i])) << i;
    }
    EXPECT_NEAR(fast[2], 0.2, 1e-12);
}

#ifdef QB_PRICER_AVX2
using Fn = simd::V (*)(simd::V) noexcept;
double one(Fn f, double x) {
    alignas(32) double out[4];
    _mm256_store_pd(out, f(simd::all(x)));
    EXPECT_EQ(out[0], out[3]);
    return out[0];
}
TEST(SimdMath, ExpLogAndNormalKeepTheirDigits) {
    Random r(4);
    for (int i = 0; i < 300'000; ++i) {
        const double x = -700 + 1'400 * r.uniform();
        ASSERT_NEAR(one(simd::exp, x) / std::exp(x), 1, 4e-16) << x;
        const double wide = std::exp(-20 + 40 * r.uniform()), near = 0.9 + 0.2 * r.uniform();
        for (const double y : {wide, near})
            ASSERT_NEAR(one(simd::log, y), std::log(y), 4e-16 * std::abs(std::log(y))) << y;
        const double z = -38 + 46 * r.uniform();
        ASSERT_NEAR(one(simd::norm_cdf, z), norm_cdf(z), 1e-15) << z;
        if (z < 0 && z > -37) {
            ASSERT_NEAR(one(simd::norm_cdf, z) / norm_cdf(z), 1, 1e-8) << z;
        }
    }
    EXPECT_EQ(one(simd::exp, 0), 1);
    EXPECT_EQ(one(simd::exp, -1e6), 0);
    EXPECT_EQ(one(simd::log, 1), 0);
    EXPECT_EQ(one(simd::norm_cdf, 0), 0.5);
    EXPECT_EQ(one(simd::norm_cdf, 100), 1);
    EXPECT_EQ(one(simd::norm_cdf, -100), 0);
}
#endif
}  // namespace
