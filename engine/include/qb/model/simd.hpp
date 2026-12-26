#pragma once
// Sixteen floats at a time. The model code is written once, against this small
// interface, and compiled for AVX2 (two registers of 8) or AVX-512 (one of 16).
//
// Both give the same bits. Two rules make that true:
//   - a*b+c is always the fused instruction, which rounds once, never a
//     multiply and an add that the compiler may or may not fuse;
//   - sum() always adds the 16 lanes in the same order.
#include <immintrin.h>

#include <cstddef>

#include "le/common/platform.hpp"

namespace qb::simd {

inline constexpr std::size_t kLanes = 16;

// Ones, then zeros: loading at offset 16-n gives a mask for the first n lanes.
alignas(64) inline constexpr std::int32_t kMaskBits[32] = {-1, -1, -1, -1, -1, -1, -1, -1,
                                                           -1, -1, -1, -1, -1, -1, -1, -1};

LE_INLINE float sum8(__m256 v) noexcept {
    const __m128 four = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    const __m128 two = _mm_add_ps(four, _mm_movehl_ps(four, four));
    return _mm_cvtss_f32(_mm_add_ss(two, _mm_movehdup_ps(two)));
}

struct Avx2 {
    // How many outputs the matrix kernel makes at once: with 16 registers there
    // is room for 6 rows x 16 columns, the weights and one input value.
    static constexpr std::size_t kTileRows = 6, kTileVectors = 1;
    static constexpr const char* kName = "AVX2";

    __m256 lo, hi;

    static LE_INLINE Avx2 set(float x) noexcept { return {_mm256_set1_ps(x), _mm256_set1_ps(x)}; }
    static LE_INLINE Avx2 load(const float* p) noexcept {
        return {_mm256_loadu_ps(p), _mm256_loadu_ps(p + 8)};
    }
    // The first n floats (n <= 16), and zeros after them. Reads nothing beyond.
    static LE_INLINE Avx2 load_first(const float* p, std::size_t n) noexcept {
        return {_mm256_maskload_ps(p, mask(n, 0)), _mm256_maskload_ps(p + 8, mask(n, 8))};
    }
    LE_INLINE void store(float* p) const noexcept {
        _mm256_storeu_ps(p, lo);
        _mm256_storeu_ps(p + 8, hi);
    }
    LE_INLINE void store_first(float* p, std::size_t n) const noexcept {
        _mm256_maskstore_ps(p, mask(n, 0), lo);
        _mm256_maskstore_ps(p + 8, mask(n, 8), hi);
    }
    LE_INLINE Avx2 first(std::size_t n) const noexcept {  // zeros after lane n
        return {_mm256_and_ps(lo, _mm256_castsi256_ps(mask(n, 0))),
                _mm256_and_ps(hi, _mm256_castsi256_ps(mask(n, 8)))};
    }
    friend LE_INLINE Avx2 operator+(Avx2 a, Avx2 b) noexcept {
        return {_mm256_add_ps(a.lo, b.lo), _mm256_add_ps(a.hi, b.hi)};
    }
    friend LE_INLINE Avx2 operator-(Avx2 a, Avx2 b) noexcept {
        return {_mm256_sub_ps(a.lo, b.lo), _mm256_sub_ps(a.hi, b.hi)};
    }
    friend LE_INLINE Avx2 operator*(Avx2 a, Avx2 b) noexcept {
        return {_mm256_mul_ps(a.lo, b.lo), _mm256_mul_ps(a.hi, b.hi)};
    }
    friend LE_INLINE Avx2 operator/(Avx2 a, Avx2 b) noexcept {
        return {_mm256_div_ps(a.lo, b.lo), _mm256_div_ps(a.hi, b.hi)};
    }
    static LE_INLINE Avx2 mul_add(Avx2 a, Avx2 b, Avx2 c) noexcept {  // a*b + c
        return {_mm256_fmadd_ps(a.lo, b.lo, c.lo), _mm256_fmadd_ps(a.hi, b.hi, c.hi)};
    }
    static LE_INLINE Avx2 max(Avx2 a, Avx2 b) noexcept {
        return {_mm256_max_ps(a.lo, b.lo), _mm256_max_ps(a.hi, b.hi)};
    }
    LE_INLINE Avx2 round() const noexcept {
        constexpr int how = _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC;
        return {_mm256_round_ps(lo, how), _mm256_round_ps(hi, how)};
    }
    // 2 to the power of a whole number from -126 to 127: write it straight into
    // the exponent bits of a float.
    LE_INLINE Avx2 power_of_two() const noexcept { return {pow2(lo), pow2(hi)}; }
    LE_INLINE float sum() const noexcept { return sum8(_mm256_add_ps(lo, hi)); }

private:
    static LE_INLINE __m256i mask(std::size_t n, std::size_t lane) noexcept {
        return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(kMaskBits + 16 - n + lane));
    }
    static LE_INLINE __m256 pow2(__m256 n) noexcept {
        const __m256i e = _mm256_add_epi32(_mm256_cvtps_epi32(n), _mm256_set1_epi32(127));
        return _mm256_castsi256_ps(_mm256_slli_epi32(e, 23));
    }
};

#if defined(__AVX512F__)
struct Avx512 {
    static constexpr std::size_t kTileRows = 10, kTileVectors = 2;  // 32 registers: 10 x 32
    static constexpr const char* kName = "AVX-512";

    __m512 v;

    static LE_INLINE Avx512 set(float x) noexcept { return {_mm512_set1_ps(x)}; }
    static LE_INLINE Avx512 load(const float* p) noexcept { return {_mm512_loadu_ps(p)}; }
    static LE_INLINE Avx512 load_first(const float* p, std::size_t n) noexcept {
        return {_mm512_maskz_loadu_ps(mask(n), p)};
    }
    LE_INLINE void store(float* p) const noexcept { _mm512_storeu_ps(p, v); }
    LE_INLINE void store_first(float* p, std::size_t n) const noexcept {
        _mm512_mask_storeu_ps(p, mask(n), v);
    }
    LE_INLINE Avx512 first(std::size_t n) const noexcept {
        return {_mm512_maskz_mov_ps(mask(n), v)};
    }
    friend LE_INLINE Avx512 operator+(Avx512 a, Avx512 b) noexcept {
        return {_mm512_add_ps(a.v, b.v)};
    }
    friend LE_INLINE Avx512 operator-(Avx512 a, Avx512 b) noexcept {
        return {_mm512_sub_ps(a.v, b.v)};
    }
    friend LE_INLINE Avx512 operator*(Avx512 a, Avx512 b) noexcept {
        return {_mm512_mul_ps(a.v, b.v)};
    }
    friend LE_INLINE Avx512 operator/(Avx512 a, Avx512 b) noexcept {
        return {_mm512_div_ps(a.v, b.v)};
    }
    static LE_INLINE Avx512 mul_add(Avx512 a, Avx512 b, Avx512 c) noexcept {
        return {_mm512_fmadd_ps(a.v, b.v, c.v)};
    }
    static LE_INLINE Avx512 max(Avx512 a, Avx512 b) noexcept {
        return {_mm512_maskz_max_ps(0xFFFF, a.v, b.v)};
    }
    LE_INLINE Avx512 round() const noexcept {
        constexpr int how = _MM_FROUND_TO_NEAREST_INT | _MM_FROUND_NO_EXC;
        return {_mm512_maskz_roundscale_ps(0xFFFF, v, how)};
    }
    LE_INLINE Avx512 power_of_two() const noexcept {
        const __m512i whole = _mm512_maskz_cvtps_epi32(0xFFFF, v);
        const __m512i e = _mm512_add_epi32(whole, _mm512_set1_epi32(127));
        return {_mm512_castsi512_ps(_mm512_maskz_slli_epi32(0xFFFF, e, 23))};
    }
    LE_INLINE float sum() const noexcept {
        const __m512d halves = _mm512_castps_pd(v);
        return sum8(_mm256_add_ps(_mm512_castps512_ps256(v),
                                  _mm256_castpd_ps(_mm512_maskz_extractf64x4_pd(0xF, halves, 1))));
    }

private:
    static LE_INLINE __mmask16 mask(std::size_t n) noexcept {
        return static_cast<__mmask16>((1U << n) - 1);
    }
};
using Best = Avx512;
#else
using Best = Avx2;
#endif

}  // namespace qb::simd
