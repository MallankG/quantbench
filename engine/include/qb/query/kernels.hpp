#pragma once
// The innermost loops: pick rows, add numbers. Each works on one batch, small
// enough that its columns stay in the CPU's first-level or second-level cache.
#include <cstddef>
#include <cstdint>
#if defined(__AVX2__)
#include <immintrin.h>
#endif

#include "qb/query/plan.hpp"

namespace qb::query {

inline constexpr std::uint32_t kBatch = 2048;
__extension__ using Int128 = __int128;

namespace kernel {

// Writes the places i with lo <= v[i] <= hi, in order, and returns how many.
// `out` needs room for n + 4. No branch on the data, so a condition that is
// true half of the time costs the same as one that is never true.
inline std::uint32_t select_range_scalar(const std::int64_t* v, std::uint32_t n, std::int64_t lo,
                                         std::int64_t hi, std::uint32_t* out) noexcept {
    std::uint32_t k = 0;
    for (std::uint32_t i = 0; i < n; ++i) {
        out[k] = i;
        k += static_cast<std::uint32_t>(v[i] >= lo) & static_cast<std::uint32_t>(v[i] <= hi);
    }
    return k;
}

#if defined(__AVX2__)
// Four rows at a time: compare, turn the result into a 4-bit number, and look up
// the shuffle that moves the matching places to the front.
struct PackTable {
    alignas(16) std::uint8_t move[16][16] = {};
    constexpr PackTable() {
        for (unsigned mask = 0; mask < 16; ++mask) {
            unsigned to = 0;
            for (unsigned lane = 0; lane < 4; ++lane)
                if (mask >> lane & 1U)
                    for (unsigned byte = 0; byte < 4; ++byte)
                        move[mask][to++] = static_cast<std::uint8_t>(lane * 4 + byte);
        }
    }
};
inline constexpr PackTable kPack;

inline std::uint32_t select_range_simd(const std::int64_t* v, std::uint32_t n, std::int64_t lo,
                                       std::int64_t hi, std::uint32_t* out) noexcept {
    const __m256i low = _mm256_set1_epi64x(lo), high = _mm256_set1_epi64x(hi);
    __m128i places = _mm_setr_epi32(0, 1, 2, 3);
    const __m128i four = _mm_set1_epi32(4);
    std::uint32_t k = 0, i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m256i x = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(v + i));
        const __m256i out_of_range =
            _mm256_or_si256(_mm256_cmpgt_epi64(low, x), _mm256_cmpgt_epi64(x, high));
        const auto keep =
            static_cast<unsigned>(_mm256_movemask_pd(_mm256_castsi256_pd(out_of_range))) ^ 15U;
        const __m128i move = _mm_load_si128(reinterpret_cast<const __m128i*>(kPack.move[keep]));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out + k), _mm_shuffle_epi8(places, move));
        k += static_cast<std::uint32_t>(_mm_popcnt_u32(keep));
        places = _mm_add_epi32(places, four);
    }
    for (; i < n; ++i) {
        out[k] = i;
        k += static_cast<std::uint32_t>(v[i] >= lo && v[i] <= hi);
    }
    return k;
}
#endif

inline std::uint32_t select_range(const std::int64_t* v, std::uint32_t n, std::int64_t lo,
                                  std::int64_t hi, std::uint32_t* out) noexcept {
#if defined(__AVX2__)
    return select_range_simd(v, n, lo, hi, out);
#else
    return select_range_scalar(v, n, lo, hi, out);
#endif
}

// Which rows of a batch count: all of them (`at` is null) or the listed ones.
struct Selection {
    const std::uint32_t* at = nullptr;
    std::uint32_t n = 0;
    std::uint32_t operator[](std::uint32_t k) const noexcept { return at ? at[k] : k; }
};
// f(row) for each. Two loops, so that the one over all rows has no lookup in it
// and the compiler can use SIMD for simple bodies.
template <class F>
inline void each(const Selection& s, F&& f) {
    if (s.at)
        for (std::uint32_t k = 0; k < s.n; ++k) f(s.at[k]);
    else
        for (std::uint32_t k = 0; k < s.n; ++k) f(k);
}

// Keeps the rows that pass. `out` may be the same memory as `s.at`.
template <class Pass>
inline std::uint32_t keep_if(const Selection& s, std::uint32_t* out, Pass&& pass) {
    std::uint32_t k = 0;
    each(s, [&](std::uint32_t i) {
        const auto ok = static_cast<std::uint32_t>(pass(i));
        out[k] = i;
        k += ok;
    });
    return k;
}

// `narrow`: every value is so small that a batch of them fits in 64 bits.
inline constexpr std::int64_t kNarrow = std::int64_t{1} << 51;
inline Int128 sum(const std::int64_t* v, const Selection& s, bool narrow) noexcept {
    if (narrow) {
        std::int64_t total = 0;
        each(s, [&](std::uint32_t i) { total += v[i]; });
        return total;
    }
    Int128 total = 0;
    each(s, [&](std::uint32_t i) { total += v[i]; });
    return total;
}
// Sum of a[i] * b[i]. `narrow`: both fit in 31 bits and the products are narrow.
inline Int128 sum_product(const std::int64_t* a, const std::int64_t* b, const Selection& s,
                          bool narrow) noexcept {
    if (narrow) {
        std::int64_t total = 0;
        each(s, [&](std::uint32_t i) {
            total +=
                std::int64_t{static_cast<std::int32_t>(a[i])} * static_cast<std::int32_t>(b[i]);
        });
        return total;
    }
    Int128 total = 0;
    each(s, [&](std::uint32_t i) { total += Int128{a[i]} * b[i]; });
    return total;
}

}  // namespace kernel
}  // namespace qb::query
