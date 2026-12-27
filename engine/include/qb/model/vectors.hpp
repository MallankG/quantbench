#pragma once
// Test vectors from Python (.qbv, see python/qb_models/ARCHITECTURE.md): some rows
// of input, and what PyTorch answered for windows of them.
#include "qb/model/model_file.hpp"

namespace qb::model {

class TestVectors {
public:
    static TestVectors load(const std::string& path, const Config& c) {
        return TestVectors(Container::load(path, "QBV1"), c);
    }
    std::size_t size() const noexcept { return starts_.size(); }
    // Window i as Python saw it before normalising: window x features.
    std::span<const float> window(std::size_t i) const {
        return rows_.subspan(starts_[i] * features_, window_ * features_);
    }
    std::span<const float, 3> probabilities(std::size_t i) const {
        return probabilities_.subspan(3 * i).first<3>();
    }

private:
    TestVectors(Container box, const Config& c)
        : box_(std::move(box)), window_(c.window), features_(c.features) {
        const auto& tensors = box_.tensors();
        const Tensor& rows = tensors.at("rows");
        check(rows.shape.size() == 2 && rows.shape[1] == features_,
              "these test vectors belong to another model");
        rows_ = rows.values;
        for (const json& s : box_.header().at("starts"))
            starts_.push_back(whole_number(s, "the start of a window", 0, rows.shape[0]));
        check(!starts_.empty() && std::ranges::max(starts_) + window_ <= rows.shape[0],
              "a window runs past the last row");
        check(tensors.at("probs").shape == Shape{starts_.size(), 3}, "probs has the wrong shape");
        probabilities_ = tensors.at("probs").values;
    }

    Container box_;
    std::size_t window_, features_;
    std::vector<std::size_t> starts_;
    std::span<const float> rows_, probabilities_;
};

}  // namespace qb::model
