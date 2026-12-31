#pragma once
// exp, log and log1p that give the same bits on every machine.
//
// The C library picks a version of these functions for the processor it finds, and the
// versions round the last digit differently: glibc's exp() gives other bits on a CPU
// without FMA (multiply and add in one step, rounded once). One digit can move a quote by
// a cent, and then two machines no longer agree on a backtest.
//
// +, -, *, / and fma() are rounded in one exact way by the standard for such numbers
// (IEEE 754), so a fixed order of them has one answer. Two rules keep it that way: the
// compiler may not merge a * b + c by itself (-ffp-contract=off in CMakeLists.txt), and
// nothing a fingerprint depends on calls the C library's exp, log, pow, sin and so on.
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace qb::portable {

inline constexpr double kLn2 = 6.93147180559945286227e-01;
// ln(2) in two parts. The first has zeros at its end, so n * kLn2High is exact.
inline constexpr double kLn2High = 6.93147180369123816490e-01, kLn2Low = 1.90821492927058770002e-10;

// exp(x) = 2^n * exp(r), where r = x - n * ln(2) is at most 0.35 either way. The series
// 1 + r + r^2/2! + ... ends at r^13. It is added up in pairs, because a processor can work
// on independent pairs at once: this runs for every event of a day.
inline double exp(double x) noexcept {
    if (!(x <= 709)) return x > 709 ? std::numeric_limits<double>::infinity() : x;  // or NaN
    if (x < -708) return 0;
    const double shifted = x * (1 / kLn2) + 0x1.8p52;  // the whole number is in the lowest bits
    const double n = shifted - 0x1.8p52;
    const double r = std::fma(n, -kLn2Low, std::fma(n, -kLn2High, x));
    const auto pair = [r](double low, double high) { return std::fma(r, high, low); };
    const double r2 = r * r, r4 = r2 * r2;
    const double a = std::fma(r2, pair(1.0 / 24, 1.0 / 120), pair(1.0 / 2, 1.0 / 6));
    const double b = std::fma(r2, pair(1.0 / 40320, 1.0 / 362880), pair(1.0 / 720, 1.0 / 5040));
    const double c =
        std::fma(r2, pair(1.0 / 479001600, 1.0 / 6227020800), pair(1.0 / 3628800, 1.0 / 39916800));
    const double tail = r2 * std::fma(r4, std::fma(r4, c, b), a);  // all that follows 1 + r
    const auto power = std::bit_cast<std::uint64_t>(shifted) + 1023;
    return (1 + (r + tail)) * std::bit_cast<double>(power << 52);
}

namespace detail {
// ln((1 + s) / (1 - s)) - 2s = 2 * (s^3/3 + s^5/5 + ...), for s up to 0.172.
inline double log_tail(double s) noexcept {
    const double z = s * s;
    double p = 1.0 / 21;
    for (int k = 19; k >= 3; k -= 2) p = std::fma(p, z, 1.0 / k);
    return 2 * s * z * p;
}
}  // namespace detail

// x = m * 2^e with m between 0.7 and 1.42, and ln(m) from the series above.
inline double log(double x) noexcept {
    if (!(x > 0))
        return x == 0 ? -std::numeric_limits<double>::infinity()
                      : std::numeric_limits<double>::quiet_NaN();
    if (x > std::numeric_limits<double>::max()) return x;
    double e = 0;
    if (x < std::numeric_limits<double>::min()) x *= 0x1p54, e = -54;  // the very small ones
    auto bits = std::bit_cast<std::uint64_t>(x);
    e += static_cast<double>(static_cast<std::int64_t>(bits >> 52) - 1023);
    double m = std::bit_cast<double>((bits & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL);
    if (m > 1.4142135623730951) m *= 0.5, e += 1;
    const double f = m - 1, s = f / (2 + f);
    // 2 * s = f - s * f exactly, and f has no rounding error.
    const double rest = detail::log_tail(s) - s * f;
    return std::fma(e, kLn2High, f + std::fma(e, kLn2Low, rest));
}

// ln(1 + x). Near 0 it must not add the 1, or the digits of x would be lost.
inline double log1p(double x) noexcept {
    if (x > -0.29 && x < 0.41) {  // the same range as in log()
        const double s = x / (2 + x);
        return x + (detail::log_tail(s) - s * x);
    }
    const double sum = 1 + x;
    if (!(sum > 0) || sum > 0x1p60) return log(sum);
    return log(sum) + (x - (sum - 1)) / sum;  // what the rounding of 1 + x lost
}

}  // namespace qb::portable
