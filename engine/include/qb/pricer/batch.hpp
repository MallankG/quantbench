#pragma once
// Price a whole list of European options together. AVX2 instructions work on four
// numbers at once, so exp, log and the normal distribution are written here for
// four numbers at once too: the standard library handles one at a time.
//
// Accuracy, checked against the scalar version in tests/test_pricer_batch.cpp:
// exp and log within 4e-16 of the value, the normal distribution within 1e-15 in
// absolute terms, a price within 2e-15 of max(spot, strike). Beyond 7 deviations
// the normal distribution keeps about 8 digits of its own tiny value, so use the
// scalar version if you care about options worth less than a trillionth of the stock.
#include <span>
#include <vector>

#include "qb/pricer/implied_vol.hpp"

#if defined(__AVX2__) && defined(__FMA__)
#include <immintrin.h>
#define QB_PRICER_AVX2 1
#endif

namespace qb {

// One array per input, so that four neighbours load with one instruction.
struct OptionBatch {
    std::vector<double> spot, strike, rate, dividend, vol, years;
    std::vector<double> sign;  // +1 call, -1 put

    std::size_t size() const noexcept { return spot.size(); }
    void add(const OptionSpec& o) {
        spot.push_back(o.spot);
        strike.push_back(o.strike);
        rate.push_back(o.rate);
        dividend.push_back(o.dividend);
        vol.push_back(o.vol);
        years.push_back(o.years);
        sign.push_back(o.sign());
    }
    OptionSpec at(std::size_t i) const {
        return {sign[i] > 0 ? OptionType::Call : OptionType::Put,
                ExerciseStyle::European,
                spot[i],
                strike[i],
                rate[i],
                dividend[i],
                vol[i],
                years[i]};
    }
};

// The simple version: the fallback for other CPUs, and the reference in tests.
inline void price_batch_scalar(const OptionBatch& in, std::span<double> out, std::size_t from = 0) {
    for (std::size_t i = from; i < in.size(); ++i)
        out[i] = black_scholes(in.sign[i], in.spot[i], in.strike[i], in.rate[i], in.dividend[i],
                               in.vol[i], in.years[i]);
}
// NaN where no volatility gives the price. `in.vol` is not read.
inline void implied_vol_batch_scalar(const OptionBatch& in, std::span<const double> price,
                                     std::span<double> out, std::size_t from = 0) {
    for (std::size_t i = from; i < in.size(); ++i) {
        try {
            OptionSpec o = in.at(i);
            o.vol = kMinVol;
            out[i] = implied_vol(o, price[i]).vol;
        } catch (const PricerError&) {
            out[i] = std::nan("");
        }
    }
}

#ifdef QB_PRICER_AVX2
namespace simd {

using V = __m256d;
inline V all(double x) noexcept { return _mm256_set1_pd(x); }
inline V mul_add(V a, V b, V c) noexcept { return _mm256_fmadd_pd(a, b, c); }  // a * b + c
inline V pick(V mask, V yes, V no) noexcept { return _mm256_blendv_pd(no, yes, mask); }
inline V flip_sign(V x, V sign) noexcept {  // x where sign > 0, -x where sign < 0
    return _mm256_xor_pd(x, _mm256_and_pd(sign, all(-0.0)));
}

// ln(2) in two parts. The first has zeros at its end, so n * kLn2High is exact.
inline constexpr double kLn2High = 6.93147180369123816490e-01, kLn2Low = 1.90821492927058770002e-10;

// exp(x) = 2^n * exp(r), where r = x - n * ln(2) is at most 0.35 either way. There
// the plain series 1 + r + r^2/2! + ... reaches full precision at r^13.
inline V exp(V x) noexcept {
    x = _mm256_min_pd(x, all(709));
    const V tiny = _mm256_cmp_pd(x, all(-708), _CMP_LT_OQ);  // becomes 0
    x = _mm256_max_pd(x, all(-708));
    const V n = _mm256_round_pd(x * all(1 / std::numbers::ln2),
                                _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC);
    V r = _mm256_fnmadd_pd(n, all(kLn2High), x);
    r = _mm256_fnmadd_pd(n, all(kLn2Low), r);
    static constexpr double kSeries[] = {1.0 / 6227020800,
                                         1.0 / 479001600,
                                         1.0 / 39916800,
                                         1.0 / 3628800,
                                         1.0 / 362880,
                                         1.0 / 40320,
                                         1.0 / 5040,
                                         1.0 / 720,
                                         1.0 / 120,
                                         1.0 / 24,
                                         1.0 / 6,
                                         0.5,
                                         1,
                                         1};
    V p = all(kSeries[0]);
    for (std::size_t i = 1; i < std::size(kSeries); ++i) p = mul_add(p, r, all(kSeries[i]));
    // Build 2^n by writing n + 1023 into the exponent bits. Adding 2^52 first puts
    // the whole number into the lowest bits.
    const __m256i bits = _mm256_castpd_si256(n + all(0x1p52 + 1023));
    const V power = _mm256_castsi256_pd(_mm256_slli_epi64(bits, 52));
    return _mm256_andnot_pd(tiny, p * power);
}

// For ordinary numbers above zero. x = m * 2^e with m near 1, and
// ln(m) = 2 * (s + s^3/3 + s^5/5 + ...) with s = (m - 1) / (m + 1), at most 0.172.
inline V log(V x) noexcept {
    const __m256i bits = _mm256_castpd_si256(x);
    // Put the exponent bits into a double: glue them below 2^52, then subtract it.
    const V glued = _mm256_castsi256_pd(
        _mm256_or_si256(_mm256_srli_epi64(bits, 52), _mm256_castpd_si256(all(0x1p52))));
    V e = glued - all(0x1p52 + 1023);
    V m = _mm256_castsi256_pd(
        _mm256_or_si256(_mm256_and_si256(bits, _mm256_set1_epi64x(0x000fffffffffffff)),
                        _mm256_castpd_si256(all(1))));
    const V big = _mm256_cmp_pd(m, all(std::numbers::sqrt2), _CMP_GT_OQ);
    m = pick(big, m * all(0.5), m);
    e = e + _mm256_and_pd(big, all(1));
    const V f = m - all(1), s = f / (m + all(1)), z = s * s;
    V p = all(1.0 / 21);
    for (int k = 19; k >= 3; k -= 2) p = mul_add(p, z, all(1.0 / k));
    // 2 * s = f - s * f exactly, and f has no rounding error. Using it keeps the
    // last digits when x is close to 1.
    const V rest = s * (all(2) * z * p - f);
    return mul_add(e, all(kLn2High), f + mul_add(e, all(kLn2Low), rest));
}

// The normal distribution's running total, by Hart's algorithm 5666 (1968) as
// printed by West, "Better approximations to cumulative normal functions" (2005):
// a ratio of two polynomials below 7.07, a continued fraction above.
inline V norm_cdf(V x) noexcept {
    const V z = _mm256_andnot_pd(all(-0.0), x);
    // exp(-z^2 / 2), with the rounding error of z^2 put back.
    const V square = z * z, lost = _mm256_fmsub_pd(z, z, square);
    const V bell = exp(all(-0.5) * square) * _mm256_fnmadd_pd(all(0.5), lost, all(1));
    static constexpr double kTop[] = {3.52624965998911e-02, 0.700383064443688, 6.37396220353165,
                                      33.912866078383,      112.079291497871,  221.213596169931,
                                      220.206867912376};
    static constexpr double kBottom[] = {8.83883476483184e-02, 1.75566716318264, 16.064177579207,
                                         86.7807322029461,     296.564248779674, 637.333633378831,
                                         793.826512519948,     440.413735824752};
    V top = all(kTop[0]), bottom = all(kBottom[0]);
    for (std::size_t i = 1; i < std::size(kTop); ++i) top = mul_add(top, z, all(kTop[i]));
    for (std::size_t i = 1; i < std::size(kBottom); ++i)
        bottom = mul_add(bottom, z, all(kBottom[i]));
    V tail = bell * top / bottom;
    const V far = _mm256_cmp_pd(z, all(7.07106781186547), _CMP_GE_OQ);
    if (_mm256_movemask_pd(far) != 0) {
        V f = z + all(0.65);
        for (int k = 4; k >= 1; --k) f = z + all(k) / f;
        tail = pick(far, bell / (f * all(2.506628274631000502)), tail);
    }
    return pick(_mm256_cmp_pd(x, all(0), _CMP_GT_OQ), all(1) - tail, tail);
}

// The parts of the formula that do not depend on volatility.
struct Fixed {
    V sign, stock, cash, log_ratio, root;

    Fixed(const OptionBatch& in, std::size_t i) noexcept {
        const V years = _mm256_loadu_pd(&in.years[i]);
        const V rate_time = _mm256_loadu_pd(&in.rate[i]) * years;
        const V dividend_time = _mm256_loadu_pd(&in.dividend[i]) * years;
        const V spot = _mm256_loadu_pd(&in.spot[i]), strike = _mm256_loadu_pd(&in.strike[i]);
        sign = _mm256_loadu_pd(&in.sign[i]);
        stock = spot * exp(-dividend_time);
        cash = strike * exp(-rate_time);
        log_ratio = log(spot / strike) + rate_time - dividend_time;
        root = _mm256_sqrt_pd(years);
    }
    V price(V vol, V& d1) const noexcept {
        const V sd = vol * root;
        d1 = log_ratio / sd + all(0.5) * sd;
        const V a = norm_cdf(flip_sign(d1, sign)), b = norm_cdf(flip_sign(d1 - sd, sign));
        return flip_sign(stock * a - cash * b, sign);
    }
};

// Four copies of solve_vol() from implied_vol.hpp, with masks instead of ifs.
// A finished lane keeps its answer while the others go on.
inline V implied_vol(const Fixed& f, V target) noexcept {
    const V lowest = _mm256_max_pd(flip_sign(f.stock - f.cash, f.sign), all(0));
    const V highest = pick(f.sign, f.cash, f.stock);  // the mask is the sign bit: set for puts
    const V possible = _mm256_and_pd(_mm256_cmp_pd(target, lowest, _CMP_GT_OQ),
                                     _mm256_cmp_pd(target, highest, _CMP_LT_OQ));
    const V no_sign = all(-0.0);
    const V bend = _mm256_sqrt_pd(all(2) * _mm256_andnot_pd(no_sign, f.log_ratio)) / f.root;
    const V at_money = target / f.stock * all(2.506628274631000502) / f.root;
    V vol = _mm256_min_pd(_mm256_max_pd(_mm256_max_pd(bend, at_money), all(0.01)), all(2));
    V low = all(kMinVol), high = all(kMaxVol), last_move = high - low;
    V done = _mm256_andnot_pd(possible, _mm256_castsi256_pd(_mm256_set1_epi64x(-1)));
    for (int i = 0; i < 100 && _mm256_movemask_pd(done) != 15; ++i) {
        V d1;
        const V miss = f.price(vol, d1) - target;
        const V vega = f.stock * f.root * exp(all(-0.5) * d1 * d1) * all(0.3989422804014326779);
        const V above = _mm256_cmp_pd(miss, all(0), _CMP_GT_OQ);
        high = pick(above, vol, high);
        low = pick(above, low, vol);
        const V newton = vol - miss / vega;
        const V move = _mm256_andnot_pd(no_sign, newton - vol);
        V good = _mm256_and_pd(_mm256_cmp_pd(newton, low, _CMP_GT_OQ),
                               _mm256_cmp_pd(newton, high, _CMP_LT_OQ));
        good = _mm256_and_pd(good, _mm256_cmp_pd(all(2) * move, last_move, _CMP_LT_OQ));
        V next = pick(good, newton, all(0.5) * (low + high));
        next = pick(_mm256_cmp_pd(miss, all(0), _CMP_EQ_OQ), vol, next);
        last_move = _mm256_andnot_pd(no_sign, next - vol);
        const V close = _mm256_cmp_pd(last_move, all(1e-13) * vol, _CMP_LE_OQ);
        vol = pick(done, vol, next);
        done = _mm256_or_pd(done, close);
    }
    const V inside = _mm256_and_pd(_mm256_cmp_pd(vol, all(kMinVol * 1.0001), _CMP_GT_OQ),
                                   _mm256_cmp_pd(vol, all(kMaxVol * 0.9999), _CMP_LT_OQ));
    return pick(_mm256_and_pd(possible, inside), vol, all(std::nan("")));
}

}  // namespace simd
#endif

inline void price_batch(const OptionBatch& in, std::span<double> out) {
    std::size_t i = 0;
#ifdef QB_PRICER_AVX2
    for (; i + 4 <= in.size(); i += 4) {
        simd::V d1;
        const simd::Fixed fixed(in, i);
        _mm256_storeu_pd(&out[i], fixed.price(_mm256_loadu_pd(&in.vol[i]), d1));
    }
#endif
    price_batch_scalar(in, out, i);  // the last few, or all of them
}

inline void implied_vol_batch(const OptionBatch& in, std::span<const double> price,
                              std::span<double> out) {
    std::size_t i = 0;
#ifdef QB_PRICER_AVX2
    for (; i + 4 <= in.size(); i += 4)
        _mm256_storeu_pd(&out[i],
                         simd::implied_vol(simd::Fixed(in, i), _mm256_loadu_pd(&price[i])));
#endif
    implied_vol_batch_scalar(in, price, out, i);
}

}  // namespace qb
