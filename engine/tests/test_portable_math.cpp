// The same bits on every machine, and close to the true value.
#include <gtest/gtest.h>

#include <random>

#include "qb/common/portable_math.hpp"

namespace {
using namespace qb;

// Distance from the value of the long double function, in steps of the last digit.
double steps_off(double got, long double truth) {
    const auto near = static_cast<double>(truth);
    const double step = std::nextafter(std::abs(near), INFINITY) - std::abs(near);
    return static_cast<double>(std::abs(static_cast<long double>(got) - truth) / step);
}

TEST(PortableMath, IsCloseToTheTrueValue) {
    std::mt19937_64 rng(1);
    std::uniform_real_distribution<double> u(0, 1);
    double exp_off = 0, log_off = 0, log1p_off = 0;
    const auto exact = [](double x) { return static_cast<long double>(x); };
    for (int i = 0; i < 1'000'000; ++i) {
        const double small = std::ldexp(u(rng) + 0.5, -(i % 50));
        for (const double x : {u(rng) * 1'400 - 700, small, -small})
            exp_off = std::max(exp_off, steps_off(portable::exp(x), std::exp(exact(x))));
        for (const double x : {std::ldexp(u(rng) + 0.5, i % 2'000 - 1'000), 1 + small})
            log_off = std::max(log_off, steps_off(portable::log(x), std::log(exact(x))));
        for (const double x : {small, -small * 0.6, 100 * u(rng)})
            log1p_off = std::max(log1p_off, steps_off(portable::log1p(x), std::log1p(exact(x))));
    }
    EXPECT_LT(exp_off, 1.5);
    EXPECT_LT(log_off, 1.5);
    EXPECT_LT(log1p_off, 1.5);
}
TEST(PortableMath, TheEdges) {
    EXPECT_EQ(portable::exp(0), 1);
    EXPECT_EQ(portable::exp(-1e9), 0);
    EXPECT_EQ(portable::exp(-INFINITY), 0);
    EXPECT_EQ(portable::exp(1e9), INFINITY);
    EXPECT_TRUE(std::isnan(portable::exp(NAN)));
    EXPECT_EQ(portable::log(1), 0);
    EXPECT_EQ(portable::log(0), -INFINITY);
    EXPECT_EQ(portable::log(INFINITY), INFINITY);
    EXPECT_TRUE(std::isnan(portable::log(-1)));
    EXPECT_TRUE(std::isnan(portable::log(NAN)));
    EXPECT_NEAR(portable::log(5e-324), -744.4400719213812, 1e-12);
    EXPECT_EQ(portable::log1p(0), 0);
    EXPECT_EQ(portable::log1p(-1), -INFINITY);
}
// These bits were written down once. A machine or a compiler that rounds in another way
// fails here, and not in the middle of a run over ten machines.
TEST(PortableMath, GivesTheBitsThatWereWrittenDown) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    const auto mix = [&h](double y) {
        h = (h ^ std::bit_cast<std::uint64_t>(y)) * 0x100000001b3ULL;
        h ^= h >> 29;
    };
    double x = 0.7;
    for (int i = 0; i < 200'000; ++i) {
        x = 3.9 * x * (1 - x);  // a chaotic series: one different digit changes all that follow
        mix(portable::exp(-20 * x));
        mix(portable::log(50 * x));
        mix(portable::log1p(3 * x));
    }
    EXPECT_EQ(h, 0x841f24f0d11961d5ULL) << std::hex << h;
}
}  // namespace
