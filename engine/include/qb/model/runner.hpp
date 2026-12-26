#pragma once
// Runs MLPLOB, the price-move model. All memory is taken in the constructor;
// predict() takes none, asks the system for nothing and does not wait. It writes
// into the runner's own working memory, so every thread needs its own runner.
//
//   window x features -> BiN -> embed -> [mix numbers, mix time] x blocks -> head -> 3
//
// A "mix" is two linear layers over one side of the picture: widen, GELU,
// narrow, add the input back where the size allows it, normalise, GELU.
#include "qb/model/bilinear_norm.hpp"
#include "qb/model/linear.hpp"
#include "qb/model/math.hpp"
#include "qb/model/model_file.hpp"

namespace qb::model {

using Probabilities = std::array<float, 3>;  // up, flat, down

template <class V = simd::Best>
class Runner {
public:
    // `most`: the largest number of windows that one call may bring.
    explicit Runner(const ModelFile& file, std::size_t most = 1)
        : config_(file.config()), most_(std::max<std::size_t>(most, 1)) {
        // Lay everything out twice: first only to count, then for real.
        lay_out(file);
        memory_ = le::MappedArray<float>(used_, le::Pages::Prefault);
        used_ = 0;
        lay_out(file);
    }

    std::size_t input_size() const noexcept { return config_.window * config_.features; }
    std::size_t memory_bytes() const noexcept { return memory_.size() * sizeof(float); }

    // One window of normalised features, oldest moment first.
    Probabilities predict(std::span<const float> window) {
        Probabilities p;
        predict(window, std::span(&p, 1));
        return p;
    }
    // Many windows, one after the other. Row for row the same bits as one by one:
    // in every layer the group only adds rows, and no row looks at another.
    void predict(std::span<const float> windows, std::span<Probabilities> out) {
        const std::size_t n = out.size();
        if (n == 0 || n > most_ || windows.size() != n * input_size())
            throw std::invalid_argument("predict: wrong number of input values");
        for (std::size_t i = 0; i < n; ++i)
            norm_.apply(windows.data() + i * input_size(), mid_ + i * input_size());
        embed_.apply(mid_, n * config_.window, x_);
        gelu<V>(x_, n * config_.window * config_.hidden);

        std::size_t moments = config_.window, numbers = config_.hidden;
        for (const Block& b : blocks_) {
            // Each mix leaves its result in x_ with the two sides swapped, which is
            // how the next mix wants it.
            mix(b.features, n, moments);
            numbers = b.features.narrow.out;
            mix(b.time, n, numbers);
            moments = b.time.narrow.out;
        }
        for (std::size_t i = 0; i < head_.size(); ++i) {
            head_[i].apply(x_, n, y_);
            if (i + 1 < head_.size()) gelu<V>(y_, n * head_[i].out);
            std::swap(x_, y_);
        }
        for (std::size_t i = 0; i < n; ++i) out[i] = softmax(x_ + i * 3);
    }

private:
    struct Mix {
        Linear<V> widen, narrow;
        const float *scale, *shift;  // of the layer normalisation
    };
    struct Block {
        Mix features, time;
    };

    // x_ holds, for each window, `rows` rows of m.widen.in numbers.
    void mix(const Mix& m, std::size_t windows, std::size_t rows) noexcept {
        const std::size_t all = windows * rows, in = m.widen.in, out = m.narrow.out;
        m.widen.apply(x_, all, mid_);
        gelu<V>(mid_, all * m.widen.out);
        m.narrow.apply(mid_, all, y_);
        if (in == out) add<V>(x_, y_, all * out);
        for (std::size_t r = 0; r < all; ++r) layer_norm<V>(y_ + r * out, out, m.scale, m.shift);
        gelu<V>(y_, all * out);
        for (std::size_t i = 0; i < windows; ++i)
            transpose(y_ + i * rows * out, rows, out, x_ + i * rows * out);
    }

    // Takes 64-byte aligned room for n floats. The first round only counts.
    float* take(std::size_t n) {
        const std::size_t at = used_;
        used_ += (n + kLanes - 1) / kLanes * kLanes;
        return memory_ ? &memory_[at] : nullptr;
    }
    const float* copy(std::span<const float> from) {
        float* to = take(from.size());
        if (to) std::ranges::copy(from, to);
        return to;
    }
    Linear<V> linear(const ModelFile& file, const std::string& name, std::size_t in,
                     std::size_t out) {
        float* strips = take(in * Linear<V>::padded(out));
        if (strips) Linear<V>::pack(file.tensor(name + ".weight").data(), in, out, strips);
        return {in, out, strips, copy(file.tensor(name + ".bias"))};
    }
    Mix make_mix(const ModelFile& file, const std::string& name, std::size_t size,
                 std::size_t block) {
        const std::size_t middle = size * config_.grow(block), out = size / config_.shrink(block);
        return {linear(file, name + ".widen", size, middle),
                linear(file, name + ".narrow", middle, out),
                copy(file.tensor(name + ".norm.weight")), copy(file.tensor(name + ".norm.bias"))};
    }
    void lay_out(const ModelFile& file) {
        const Config& c = config_;
        blocks_.clear(), head_.clear();
        // Weights, in the order they are used: the CPU then loads them ahead.
        const BilinearNorm::Learned learned{
            copy(file.tensor("bin.time_scale")),    copy(file.tensor("bin.time_shift")),
            copy(file.tensor("bin.feature_scale")), copy(file.tensor("bin.feature_shift")),
            file.tensor("bin.time_weight")[0],      file.tensor("bin.feature_weight")[0]};
        embed_ = linear(file, "embed", c.features, c.hidden);
        for (std::size_t b = 0; b < c.blocks; ++b)
            blocks_.push_back({make_mix(file, "feature_mix." + std::to_string(b), c.hidden, b),
                               make_mix(file, "time_mix." + std::to_string(b), c.window, b)});
        const std::vector<std::size_t> sizes = c.head();
        for (std::size_t i = 0; i + 1 < sizes.size(); ++i)
            head_.push_back(linear(file, "head." + std::to_string(i), sizes[i], sizes[i + 1]));

        // Working memory. 4 is the most that a mix widens.
        const std::size_t picture = most_ * c.window * std::max(c.hidden, c.features);
        x_ = take(picture);
        y_ = take(picture);
        mid_ = take(4 * picture);
        norm_ = BilinearNorm(c.window, c.features, learned,
                             reinterpret_cast<double*>(take(8 * c.features)));
    }

    Config config_;
    std::size_t most_, used_ = 0;
    le::MappedArray<float> memory_;
    BilinearNorm norm_;
    Linear<V> embed_;
    std::vector<Block> blocks_;
    std::vector<Linear<V>> head_;
    float *x_ = nullptr, *y_ = nullptr, *mid_ = nullptr;
};

}  // namespace qb::model
