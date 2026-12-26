#pragma once
// Bit-packing: 256 numbers that need W bits each are stored in 256 * W bits.
//
// The layout is made for AVX2, which works on eight 32-bit numbers ("lanes") at
// once. Number i goes to lane i % 8, and each lane is packed by itself:
//
//   register 0:  v0  v1  v2  ... v7     the lowest W bits of each lane
//                v8  v9  v10 ... v15    the next W bits
//                ...
//
// One shift then unpacks eight neighbours that already are in the right order.
// The width is a template parameter, so the compiler knows every shift amount
// and unrolls all 32 rows: there is no loop and no branch inside a miniblock.
#include <immintrin.h>

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <utility>

namespace qb::bitpack {

inline constexpr std::uint32_t kMini = 256;    // numbers in one miniblock
inline constexpr std::uint32_t kRows = 32;     // registers in one unpacked miniblock
inline constexpr std::uint32_t kMaxWidth = 32;

constexpr std::size_t packed_bytes(std::uint32_t width) noexcept { return width * 32U; }

namespace detail {

// --- One lane at a time: slow, plain, and the definition of the layout ---

inline void pack_scalar(const std::uint32_t* in, std::uint32_t width, std::uint8_t* out) noexcept {
    std::memset(out, 0, packed_bytes(width));
    for (std::uint32_t i = 0; i < kMini; ++i) {
        const std::uint32_t lane = i % 8, bit = i / 8 * width;
        for (std::uint32_t b = 0; b < width; ++b) {
            // Where bit b of this number goes: 32-bit word (bit + b) / 32 of the lane.
            const std::uint32_t to = ((bit + b) / 32 * 8 + lane) * 32 + (bit + b) % 32;
            out[to / 8] = static_cast<std::uint8_t>(out[to / 8] | ((in[i] >> b & 1U) << (to % 8)));
        }
    }
}
inline void unpack_scalar(const std::uint8_t* in, std::uint32_t width, std::uint32_t* out) noexcept {
    std::uint32_t words[8 * (kMaxWidth + 1)] = {};
    std::memcpy(words, in, packed_bytes(width));
    const std::uint64_t mask = (std::uint64_t{1} << width) - 1;
    for (std::uint32_t i = 0; i < kMini; ++i) {
        const std::uint32_t lane = i % 8, bit = i / 8 * width;
        const std::uint32_t* w = words + bit / 32 * 8 + lane;
        const std::uint64_t two_words = w[0] | std::uint64_t{w[8]} << 32;
        out[i] = static_cast<std::uint32_t>(two_words >> (bit % 32) & mask);
    }
}

// --- Eight lanes at a time ---

inline __m256i load(const void* p) noexcept {
    return _mm256_loadu_si256(static_cast<const __m256i*>(p));
}
inline void store(void* p, __m256i v) noexcept {
    _mm256_storeu_si256(static_cast<__m256i*>(p), v);
}

template <std::uint32_t W, std::uint32_t Row>
__attribute__((always_inline)) inline __m256i unpack_row(const std::uint8_t* in) noexcept {
    if constexpr (W == 0) {
        return _mm256_setzero_si256();
    } else {
        constexpr std::uint32_t word = Row * W / 32, shift = Row * W % 32;
        __m256i v = _mm256_srli_epi32(load(in + word * 32), shift);
        if constexpr (shift + W > 32)  // the number continues in the next word
            v = _mm256_or_si256(v, _mm256_slli_epi32(load(in + (word + 1) * 32), 32 - shift));
        if constexpr (shift + W != 32)  // then the shift alone left other numbers' bits
            v = _mm256_and_si256(v, _mm256_set1_epi32(static_cast<int>((1ULL << W) - 1)));
        return v;
    }
}

template <std::uint32_t W, std::uint32_t Row>
__attribute__((always_inline)) inline void pack_row(const std::uint32_t* in, __m256i* words) noexcept {
    constexpr std::uint32_t word = Row * W / 32, shift = Row * W % 32;
    const __m256i v = load(in + Row * 8);
    words[word] = shift == 0 ? v : _mm256_or_si256(words[word], _mm256_slli_epi32(v, shift));
    if constexpr (shift + W > 32) words[word + 1] = _mm256_srli_epi32(v, 32 - shift);
}

template <std::uint32_t W>
void pack_simd(const std::uint32_t* in, std::uint8_t* out) noexcept {
    if constexpr (W > 0) {
        __m256i words[W];
        [&]<std::uint32_t... Row>(std::integer_sequence<std::uint32_t, Row...>) {
            (pack_row<W, Row>(in, words), ...);
        }(std::make_integer_sequence<std::uint32_t, kRows>{});
        std::memcpy(out, words, sizeof words);
    }
}

// What a miniblock really stores: out[i] = base + scale * number[i], in 64 bits.
template <std::uint32_t W, bool Scaled>
void unpack_simd(const std::uint8_t* in, std::int64_t base, std::uint32_t scale,
                 std::int64_t* out) noexcept {
    const __m256i b = _mm256_set1_epi64x(base), s = _mm256_set1_epi64x(scale);
    const auto widen = [&](__m128i four, std::int64_t* to) __attribute__((always_inline)) {
        __m256i v = _mm256_cvtepu32_epi64(four);
        if constexpr (Scaled) v = _mm256_mul_epu32(v, s);
        store(to, _mm256_add_epi64(v, b));
    };
    [&]<std::uint32_t... Row>(std::integer_sequence<std::uint32_t, Row...>) {
        ([&] {
            const __m256i v = unpack_row<W, Row>(in);
            widen(_mm256_castsi256_si128(v), out + Row * 8);
            widen(_mm256_extracti128_si256(v, 1), out + Row * 8 + 4);
        }(), ...);
    }(std::make_integer_sequence<std::uint32_t, kRows>{});
}

using PackFn = void (*)(const std::uint32_t*, std::uint8_t*) noexcept;
using UnpackFn = void (*)(const std::uint8_t*, std::int64_t, std::uint32_t, std::int64_t*) noexcept;
inline constexpr auto kPack = []<std::uint32_t... W>(std::integer_sequence<std::uint32_t, W...>) {
    return std::array<PackFn, sizeof...(W)>{pack_simd<W>...};
}(std::make_integer_sequence<std::uint32_t, kMaxWidth + 1>{});
template <bool Scaled>
inline constexpr auto kUnpack = []<std::uint32_t... W>(std::integer_sequence<std::uint32_t, W...>) {
    return std::array<UnpackFn, sizeof...(W)>{unpack_simd<W, Scaled>...};
}(std::make_integer_sequence<std::uint32_t, kMaxWidth + 1>{});

}  // namespace detail

// Every number must fit in `width` bits. Writes packed_bytes(width) bytes.
template <bool Simd = true>
void pack(const std::uint32_t* in, std::uint32_t width, std::uint8_t* out) noexcept {
    if constexpr (Simd) detail::kPack[width](in, out);
    else detail::pack_scalar(in, width, out);
}

// out[i] = base + scale * number[i] for 256 numbers. Reads packed_bytes(width) bytes.
template <bool Simd = true>
void unpack(const std::uint8_t* in, std::uint32_t width, std::int64_t base, std::uint32_t scale,
            std::int64_t* out) noexcept {
    if constexpr (Simd) {
        const auto& table = scale == 1 ? detail::kUnpack<false> : detail::kUnpack<true>;
        table[width](in, base, scale, out);
    } else {
        std::uint32_t v[kMini];
        detail::unpack_scalar(in, width, v);
        for (std::uint32_t i = 0; i < kMini; ++i)
            out[i] = static_cast<std::int64_t>(static_cast<std::uint64_t>(base) +
                                               std::uint64_t{scale} * v[i]);
    }
}

// Turns 256 differences into values: out[i] = start + v[0] + ... + v[i].
// Returns the last one, where the next miniblock goes on.
template <bool Simd = true>
std::int64_t prefix_sum(std::int64_t* v, std::int64_t start) noexcept {
    if constexpr (Simd) {
        __m256i sum = _mm256_set1_epi64x(start);
        for (std::uint32_t i = 0; i < kMini; i += 4) {
            __m256i x = detail::load(v + i);                          // a, b, c, d
            x = _mm256_add_epi64(x, _mm256_slli_si256(x, 8));         // a, a+b, c, c+d
            const __m256i low = _mm256_permute4x64_epi64(x, 0b01'01'01'01);  // a+b everywhere
            x = _mm256_add_epi64(x, _mm256_blend_epi32(_mm256_setzero_si256(), low, 0xF0));
            x = _mm256_add_epi64(x, sum);
            detail::store(v + i, x);
            sum = _mm256_permute4x64_epi64(x, 0b11'11'11'11);  // the last one everywhere
        }
        return v[kMini - 1];
    } else {
        auto sum = static_cast<std::uint64_t>(start);
        for (std::uint32_t i = 0; i < kMini; ++i) {
            sum += static_cast<std::uint64_t>(v[i]);
            v[i] = static_cast<std::int64_t>(sum);
        }
        return static_cast<std::int64_t>(sum);
    }
}

// Spreads `count` packed values out to the rows whose bit is set in `mask`, and
// puts 0 in all others. Works in place, from the last row to the first: a value
// never moves to an earlier row, so nothing is overwritten before it was read.
// `rows` is rounded up to a multiple of 64. Needs 3 values of room behind it.
template <bool Simd = true>
void spread(std::int64_t* v, std::uint32_t count, const std::uint64_t* mask,
            std::uint32_t rows) noexcept {
    std::uint32_t from = count;
    if constexpr (Simd) {
        // For each group of 4 bits: which packed value each of the 4 rows gets,
        // as pairs of 32-bit lanes, because AVX2 cannot permute 64-bit ones freely.
        alignas(32) static constexpr auto order = [] {
            std::array<std::array<std::int32_t, 8>, 16> t{};
            for (std::size_t m = 0; m < 16; ++m)
                for (std::size_t row = 0, k = 0; row < 4; ++row) {
                    t[m][row * 2] = static_cast<std::int32_t>(k * 2);
                    t[m][row * 2 + 1] = static_cast<std::int32_t>(k * 2 + 1);
                    k += m >> row & 1;
                }
            return t;
        }();
        alignas(32) static constexpr auto keep = [] {
            std::array<std::array<std::int64_t, 4>, 16> t{};
            for (std::size_t m = 0; m < 16; ++m)
                for (std::size_t row = 0; row < 4; ++row) t[m][row] = m >> row & 1 ? -1 : 0;
            return t;
        }();
        for (std::uint32_t w = (rows + 63) / 64; w-- > 0;) {
            const std::uint64_t word = mask[w];
            for (std::uint32_t row = 64; row > 0;) {
                row -= 4;
                const auto m = static_cast<std::size_t>(word >> row & 15);
                from -= static_cast<std::uint32_t>(std::popcount(m));
                const __m256i x = _mm256_permutevar8x32_epi32(detail::load(v + from),
                                                              detail::load(order[m].data()));
                detail::store(v + w * 64 + row,
                              _mm256_and_si256(x, detail::load(keep[m].data())));
            }
        }
    } else {
        for (std::uint32_t row = (rows + 63) / 64 * 64; row-- > 0;)
            v[row] = mask[row / 64] >> (row % 64) & 1 ? v[--from] : 0;
    }
}

}  // namespace qb::bitpack
