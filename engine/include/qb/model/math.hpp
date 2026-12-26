#pragma once
// The model's small functions: GELU, layer normalisation, softmax.
#include <algorithm>
#include <array>
#include <cmath>

#include "qb/model/simd.hpp"

namespace qb::model {

using simd::kLanes;

// e to the power x, for x between -87 and 88. Relative error below 2e-7.
template <class V>
LE_INLINE V exp(V x) noexcept {
    // x = n ln2 + r with a whole n, so e^x = 2^n e^r with a tiny r. ln2 is split
    // in two, because n * ln2 in one float would lose the last bits of r.
    const V n = (x * V::set(1.44269504F)).round();
    V r = V::mul_add(n, V::set(-0.693359375F), x);
    r = V::mul_add(n, V::set(2.12194440e-4F), r);
    // 1 + r + r^2/2! + ... + r^7/7!
    V p = V::set(1.0F / 5040);
    for (const float c : {1.0F / 720, 1.0F / 120, 1.0F / 24, 1.0F / 6, 0.5F, 1.0F, 1.0F})
        p = V::mul_add(p, r, V::set(c));
    return p * n.power_of_two();
}

// Made by scripts/fit_gelu.py. Highest power first.
inline constexpr std::array<float, 9> kGeluTail{
    0.0383784026F, -0.169166639F, 0.22866109F,  -0.0765075535F,  0.142536208F,
    0.0946832597F, 0.121920399F,  0.11948768F,  7.16925342e-06F,
};

// GELU(x) = x * P(Z < x), with Z from the normal bell curve. It is a smooth
// version of max(x, 0). This is PyTorch's default, the exact one (not tanh).
//
// With a = |x| the same thing is max(x, 0) - a * tail(a), where tail(a) is the
// chance that Z is above a. And tail(a) = e^(-a*a/2) * h(a), where h is a very
// smooth curve: a polynomial in t = 1 / (1 + 0.3 a) follows it to 6e-8 of its
// value. Error against the true GELU:
// below 1.3e-7 for |x| <= 1, and below 1.3e-7 times |x| above (tested).
template <class V>
LE_INLINE V gelu(V x) noexcept {
    const V zero = V::set(0.0F), one = V::set(1.0F);
    const V a = V::max(x, zero - x);
    const V t = one / V::mul_add(a, V::set(0.3F), one);
    V h = V::set(kGeluTail[0]);
    for (std::size_t i = 1; i < kGeluTail.size(); ++i)
        h = V::mul_add(h, t, V::set(kGeluTail[i]));
    // Beyond |x| = 12.6 the tail is below 1e-34. Stopping there keeps 2^n valid.
    const V bell = exp(V::max(a * a * V::set(-0.5F), V::set(-80.0F)));
    return V::mul_add(zero - a * bell, h, V::max(x, zero));
}
template <class V>
void gelu(float* x, std::size_t n) noexcept {
    std::size_t i = 0;
    for (; i + kLanes <= n; i += kLanes) gelu(V::load(x + i)).store(x + i);
    if (i < n) gelu(V::load_first(x + i, n - i)).store_first(x + i, n - i);
}

// Brings one row to average 0 and variance 1, then scales and shifts each value.
template <class V>
void layer_norm(float* x, std::size_t n, const float* scale, const float* shift) noexcept {
    const auto count = static_cast<float>(n);
    const std::size_t whole = n / kLanes * kLanes, rest = n - whole;
    V total = V::load_first(x + whole, rest);
    for (std::size_t i = 0; i < whole; i += kLanes) total = total + V::load(x + i);
    const V mean = V::set(total.sum() / count);

    const V last = (V::load_first(x + whole, rest) - mean).first(rest);
    V squares = last * last;
    for (std::size_t i = 0; i < whole; i += kLanes) {
        const V d = V::load(x + i) - mean;
        squares = V::mul_add(d, d, squares);
    }
    constexpr float kEpsilon = 1e-5F;  // PyTorch's default. It stops a division by zero
    const V over_std = V::set(1.0F / std::sqrt(squares.sum() / count + kEpsilon));

    for (std::size_t i = 0; i < whole; i += kLanes)
        V::mul_add((V::load(x + i) - mean) * over_std, V::load(scale + i), V::load(shift + i))
            .store(x + i);
    if (rest)
        V::mul_add(last * over_std, V::load_first(scale + whole, rest),
                   V::load_first(shift + whole, rest))
            .store_first(x + whole, rest);
}

// to[i] += x[i]
template <class V>
void add(const float* x, float* to, std::size_t n) noexcept {
    std::size_t i = 0;
    for (; i + kLanes <= n; i += kLanes) (V::load(x + i) + V::load(to + i)).store(to + i);
    if (i < n) (V::load_first(x + i, n - i) + V::load_first(to + i, n - i)).store_first(to + i, n - i);
}

// Swaps the two sides of a table, in squares of 16, so that it does not jump
// through memory on either side.
inline void transpose(const float* x, std::size_t rows, std::size_t columns, float* to) noexcept {
    for (std::size_t r0 = 0; r0 < rows; r0 += kLanes)
        for (std::size_t c0 = 0; c0 < columns; c0 += kLanes)
            for (std::size_t r = r0; r < std::min(r0 + kLanes, rows); ++r)
                for (std::size_t c = c0; c < std::min(c0 + kLanes, columns); ++c)
                    to[c * rows + r] = x[r * columns + c];
}

// Three scores to three probabilities. Plain code: three numbers fill no register.
inline std::array<float, 3> softmax(const float* s) noexcept {
    const float top = std::max({s[0], s[1], s[2]});  // so that e^x cannot overflow
    const std::array<float, 3> e{std::exp(s[0] - top), std::exp(s[1] - top),
                                 std::exp(s[2] - top)};
    const float total = e[0] + e[1] + e[2];
    return {e[0] / total, e[1] / total, e[2] / total};
}

}  // namespace qb::model
