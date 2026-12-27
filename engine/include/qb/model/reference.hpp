#pragma once
// MLPLOB again, as plainly as possible: one number at a time, no tricks. The
// tests hold the fast runner against it, and the benchmark shows what SIMD buys.
#include <array>

#include "qb/model/model_file.hpp"

namespace qb::model {

class ReferenceRunner {
public:
    explicit ReferenceRunner(const ModelFile& file) : file_(file) {}

    std::array<float, 3> predict(std::span<const float> window) const {
        const Config& c = file_.config();
        std::vector<float> x = normalise(window);
        x = linear("embed", x);
        for (float& v : x) v = gelu(v);
        std::size_t moments = c.window, numbers = c.hidden;
        for (std::size_t b = 0; b < c.blocks; ++b) {
            x = mix("feature_mix." + std::to_string(b), x, numbers);
            numbers /= c.shrink(b);
            x = swap_sides(x, moments, numbers);
            x = mix("time_mix." + std::to_string(b), x, moments);
            moments /= c.shrink(b);
            x = swap_sides(x, numbers, moments);
        }
        const std::size_t layers = c.head().size() - 1;
        for (std::size_t i = 0; i < layers; ++i) {
            x = linear("head." + std::to_string(i), x);
            if (i + 1 < layers)
                for (float& v : x) v = gelu(v);
        }
        const float top = std::max({x[0], x[1], x[2]});
        const float total = std::exp(x[0] - top) + std::exp(x[1] - top) + std::exp(x[2] - top);
        return {std::exp(x[0] - top) / total, std::exp(x[1] - top) / total,
                std::exp(x[2] - top) / total};
    }

    static float gelu(float x) { return 0.5F * x * (1.0F + std::erf(x * 0.707106781F)); }

private:
    // Every row of x through one layer. The row length comes from the weights.
    std::vector<float> linear(const std::string& name, const std::vector<float>& x) const {
        const auto w = file_.tensor(name + ".weight"), shift = file_.tensor(name + ".bias");
        const std::size_t out = shift.size(), in = w.size() / out, rows = x.size() / in;
        std::vector<float> y(rows * out);
        for (std::size_t r = 0; r < rows; ++r)
            for (std::size_t j = 0; j < out; ++j) {
                float s = shift[j];
                for (std::size_t k = 0; k < in; ++k) s += w[j * in + k] * x[r * in + k];
                y[r * out + j] = s;
            }
        return y;
    }
    std::vector<float> mix(const std::string& name, const std::vector<float>& x,
                           std::size_t in) const {
        std::vector<float> y = linear(name + ".widen", x);
        for (float& v : y) v = gelu(v);
        y = linear(name + ".narrow", y);
        const auto scale = file_.tensor(name + ".norm.weight");
        const auto shift = file_.tensor(name + ".norm.bias");
        const std::size_t out = scale.size();
        if (in == out)
            for (std::size_t i = 0; i < y.size(); ++i) y[i] += x[i];
        for (std::size_t r = 0; r < y.size(); r += out) {
            float mean = 0, variance = 0;
            for (std::size_t j = 0; j < out; ++j) mean += y[r + j] / static_cast<float>(out);
            for (std::size_t j = 0; j < out; ++j)
                variance += (y[r + j] - mean) * (y[r + j] - mean) / static_cast<float>(out);
            for (std::size_t j = 0; j < out; ++j)
                y[r + j] =
                    gelu((y[r + j] - mean) / std::sqrt(variance + 1e-5F) * scale[j] + shift[j]);
        }
        return y;
    }
    static std::vector<float> swap_sides(const std::vector<float>& x, std::size_t rows,
                                         std::size_t columns) {
        std::vector<float> y(x.size());
        for (std::size_t r = 0; r < rows; ++r)
            for (std::size_t c = 0; c < columns; ++c) y[c * rows + r] = x[r * columns + c];
        return y;
    }

    std::vector<float> normalise(std::span<const float> x) const {
        const std::size_t rows = file_.config().window, columns = file_.config().features;
        const auto weight = [&](const char* name) { return std::max(file_.tensor(name)[0], 0.0F); };
        std::vector<float> y(x.size());
        // `at(i)` names the i-th of the n values that are normalised together.
        const auto measure = [&](std::size_t n, auto at) {
            double mean = 0, squares = 0;
            for (std::size_t i = 0; i < n; ++i) mean += double{x[at(i)]} / static_cast<double>(n);
            for (std::size_t i = 0; i < n; ++i) squares += std::pow(double{x[at(i)]} - mean, 2.0);
            auto spread = static_cast<float>(std::sqrt(squares / static_cast<double>(n - 1)));
            if (spread < 1e-4F) spread = 1.0F;
            return std::pair{static_cast<float>(mean), spread};
        };
        for (std::size_t f = 0; f < columns; ++f) {  // each feature over time
            const auto at = [&](std::size_t t) { return t * columns + f; };
            const auto [mean, spread] = measure(rows, at);
            const float scale = file_.tensor("bin.time_scale")[f],
                        shift = file_.tensor("bin.time_shift")[f];
            for (std::size_t t = 0; t < rows; ++t)
                y[at(t)] +=
                    weight("bin.time_weight") * ((x[at(t)] - mean) / spread * scale + shift);
        }
        for (std::size_t t = 0; t < rows; ++t) {  // each moment over its features
            const auto at = [&](std::size_t f) { return t * columns + f; };
            const auto [mean, spread] = measure(columns, at);
            const float scale = file_.tensor("bin.feature_scale")[t],
                        shift = file_.tensor("bin.feature_shift")[t];
            for (std::size_t f = 0; f < columns; ++f)
                y[at(f)] +=
                    weight("bin.feature_weight") * ((x[at(f)] - mean) / spread * scale + shift);
        }
        return y;
    }

    const ModelFile& file_;
};

}  // namespace qb::model
