#pragma once
// Shared by the test_model_*.cpp programs: run each test for every kind of SIMD
// that this CPU and this build have, and random numbers with fixed seeds.
#include <gtest/gtest.h>

#include <random>
#include <vector>

#include "qb/model/simd.hpp"

namespace qb::model::testing {

#if defined(__AVX512F__)
using Simds = ::testing::Types<simd::Avx2, simd::Avx512>;
#else
using Simds = ::testing::Types<simd::Avx2>;
#endif

inline std::vector<float> random_floats(std::size_t n, std::uint64_t seed, float size = 1.0F) {
    std::mt19937_64 random(seed);
    std::normal_distribution<float> normal(0.0F, size);
    std::vector<float> v(n);
    for (float& x : v) x = normal(random);
    return v;
}

}  // namespace qb::model::testing
