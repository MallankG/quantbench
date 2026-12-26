#pragma once
// The first layer of MLPLOB ("BiN"). It normalises the window twice: each
// feature over time, and each moment over its features. Then it adds the two,
// each with a learned weight.
//
// Sums run in double precision. In a quiet minute a price column moves by less
// than a thousandth around a value near 1, and a float has only 7 digits, so
// the spread would be mostly rounding noise. The average and the spread are then
// rounded to float, because PyTorch does the same: with such small spreads even
// that last rounding shows up in the output.
#include <algorithm>
#include <cmath>
#include <cstddef>

namespace qb::model {

class BilinearNorm {
public:
    struct Learned {
        const float *time_scale, *time_shift;        // one per feature
        const float *feature_scale, *feature_shift;  // one per moment
        float time_weight, feature_weight;
    };
    BilinearNorm() = default;
    // `scratch`: room for 4 numbers per feature.
    BilinearNorm(std::size_t window, std::size_t features, Learned learned,
                 double* scratch) noexcept
        : window_(window), features_(features), learned_(learned), scratch_(scratch) {
        // As in the Python model: a negative weight counts as zero.
        learned_.time_weight = std::max(learned_.time_weight, 0.0F);
        learned_.feature_weight = std::max(learned_.feature_weight, 0.0F);
    }

    // window x features, row by row: one row is one moment.
    void apply(const float* x, float* out) const noexcept {
        const std::size_t n = features_;
        double* mean = scratch_;
        double* squares = scratch_ + n;
        std::fill_n(scratch_, 2 * n, 0.0);
        for (std::size_t t = 0; t < window_; ++t)
            for (std::size_t f = 0; f < n; ++f) mean[f] += double{x[t * n + f]};
        for (std::size_t f = 0; f < n; ++f) mean[f] /= static_cast<double>(window_);
        for (std::size_t t = 0; t < window_; ++t)
            for (std::size_t f = 0; f < n; ++f)
                squares[f] = add_square(squares[f], double{x[t * n + f]} - mean[f]);
        auto* middle = reinterpret_cast<float*>(scratch_ + 2 * n);
        float* spread = middle + n;
        for (std::size_t f = 0; f < n; ++f) {
            middle[f] = static_cast<float>(mean[f]);
            spread[f] = spread_of(squares[f], window_);
        }

        for (std::size_t t = 0; t < window_; ++t) {
            const float* row = x + t * n;
            const double average =
                sum(n, [&](double so_far, std::size_t f) { return so_far + double{row[f]}; }) /
                static_cast<double>(n);
            const float row_spread = spread_of(
                sum(n, [&](double so_far,
                           std::size_t f) { return add_square(so_far, double{row[f]} - average); }),
                n);
            const auto row_middle = static_cast<float>(average);
            for (std::size_t f = 0; f < n; ++f) {
                const float over_time = std::fma((row[f] - middle[f]) / spread[f],
                                                 learned_.time_scale[f], learned_.time_shift[f]);
                const float over_features =
                    std::fma((row[f] - row_middle) / row_spread, learned_.feature_scale[t],
                             learned_.feature_shift[t]);
                out[t * n + f] = std::fma(learned_.time_weight, over_time,
                                          learned_.feature_weight * over_features);
            }
        }
    }

private:
    static double add_square(double so_far, double v) noexcept { return std::fma(v, v, so_far); }
    // Standard deviation, dividing by n - 1. A value that hardly moves is only
    // centred: dividing by almost nothing would blow up its noise.
    static float spread_of(double squares, std::size_t n) noexcept {
        const auto s = static_cast<float>(std::sqrt(squares / static_cast<double>(n - 1)));
        return s < 1e-4F ? 1.0F : s;
    }
    // add(so_far, i) for all i. Eight running sums instead of one, so that the
    // compiler can use SIMD.
    template <class F>
    static double sum(std::size_t n, F&& add) noexcept {
        double lane[8] = {};
        std::size_t i = 0;
        for (; i + 8 <= n; i += 8)
            for (std::size_t k = 0; k < 8; ++k) lane[k] = add(lane[k], i + k);
        for (std::size_t k = 0; i + k < n; ++k) lane[k] = add(lane[k], i + k);
        for (std::size_t half = 4; half > 0; half /= 2)
            for (std::size_t k = 0; k < half; ++k) lane[k] += lane[k + half];
        return lane[0];
    }

    std::size_t window_ = 0, features_ = 0;
    Learned learned_{};
    double* scratch_ = nullptr;
};

}  // namespace qb::model
