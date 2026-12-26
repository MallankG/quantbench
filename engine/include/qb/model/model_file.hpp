#pragma once
// A price-move model from a .qbm file. After this file the rest of the code may
// trust every size, every name and every number.
#include "qb/model/container.hpp"

namespace qb::model {

struct Config {
    std::size_t window = 0;    // market events in one input
    std::size_t features = 0;  // numbers per event
    std::size_t hidden = 0;    // numbers per event inside the network
    std::size_t blocks = 0;    // each block mixes along the numbers, then along time

    // Every block keeps the size of the picture, only the last one shrinks both sides.
    std::size_t grow(std::size_t block) const noexcept { return block + 1 == blocks ? 2 : 4; }
    std::size_t shrink(std::size_t block) const noexcept { return block + 1 == blocks ? 4 : 1; }
    // Sizes of the final layers: from the shrunk picture, by a quarter each time,
    // until 128 or less, and then to the three scores.
    std::vector<std::size_t> head() const {
        std::vector<std::size_t> sizes{(hidden / 4) * (window / 4)};
        while (sizes.back() > 128) sizes.push_back(sizes.back() / 4);
        sizes.push_back(3);
        return sizes;
    }
};

// What the file must hold, no more and no less. The names and their order are
// those of python/qb_models/ARCHITECTURE.md.
inline std::vector<std::pair<std::string, Shape>> tensors_of(const Config& c) {
    std::vector<std::pair<std::string, Shape>> all{
        {"bin.time_scale", {c.features}},  {"bin.time_shift", {c.features}},
        {"bin.feature_scale", {c.window}}, {"bin.feature_shift", {c.window}},
        {"bin.time_weight", {1}},          {"bin.feature_weight", {1}},
    };
    const auto linear = [&](const std::string& name, std::size_t in, std::size_t out) {
        all.push_back({name + ".weight", {out, in}});
        all.push_back({name + ".bias", {out}});
    };
    const auto mixer = [&](const std::string& name, std::size_t size, std::size_t b) {
        linear(name + ".widen", size, size * c.grow(b));
        linear(name + ".narrow", size * c.grow(b), size / c.shrink(b));
        all.push_back({name + ".norm.weight", {size / c.shrink(b)}});
        all.push_back({name + ".norm.bias", {size / c.shrink(b)}});
    };
    linear("embed", c.features, c.hidden);
    for (std::size_t b = 0; b < c.blocks; ++b) {
        mixer("feature_mix." + std::to_string(b), c.hidden, b);
        mixer("time_mix." + std::to_string(b), c.window, b);
    }
    const std::vector<std::size_t> sizes = c.head();
    for (std::size_t i = 0; i + 1 < sizes.size(); ++i)
        linear("head." + std::to_string(i), sizes[i], sizes[i + 1]);
    return all;
}

class ModelFile {
public:
    explicit ModelFile(std::span<const std::uint8_t> file) : ModelFile(Container(file, "QBM1")) {}
    static ModelFile load(const std::string& path) {
        Container box = Container::load(path, "QBM1");
        try {
            return ModelFile(std::move(box));
        } catch (const std::exception& e) {
            throw std::runtime_error(path + ": " + e.what());
        }
    }

    const Config& config() const noexcept { return config_; }
    const std::vector<std::string>& features() const noexcept { return features_; }
    const std::string& trained_on() const noexcept { return trained_on_; }
    // Input = (raw value - mean) / std, per feature.
    const std::vector<float>& mean() const noexcept { return mean_; }
    const std::vector<float>& std_dev() const noexcept { return std_; }
    // Only names from tensors_of(config()).
    std::span<const float> tensor(const std::string& name) const {
        return box_.tensors().at(name).values;
    }

private:
    explicit ModelFile(Container box) : box_(std::move(box)) {
        const json& h = box_.header();
        check(h.value("arch", "") == "mlplob" && h.at("version") == 1,
              "the header must say arch mlplob, version 1");
        check(h.at("labels") == json({"up", "flat", "down"}),
              "labels must be up, flat, down, in this order");
        const json& c = h.at("config");
        config_.window = whole_number(c.at("window"), "window", 4, 4096);
        config_.features = whole_number(c.at("features"), "features", 2, 1024);
        config_.hidden = whole_number(c.at("hidden"), "hidden", 4, 1024);
        config_.blocks = whole_number(c.at("blocks"), "blocks", 1, 16);

        features_ = h.at("features").get<std::vector<std::string>>();
        mean_ = h.at("normalize").at("mean").get<std::vector<float>>();
        std_ = h.at("normalize").at("std").get<std::vector<float>>();
        trained_on_ = h.at("trained_on").get<std::string>();
        const std::size_t n = config_.features;
        check(features_.size() == n && mean_.size() == n && std_.size() == n,
              "features, mean and std must each have " + std::to_string(n) + " entries");
        check(std::ranges::all_of(mean_, [](float v) { return std::isfinite(v); }) &&
                  std::ranges::all_of(std_, [](float v) { return std::isfinite(v) && v > 0; }),
              "every mean must be a number, and every std a number above 0");

        const auto wanted = tensors_of(config_);
        for (const auto& [name, shape] : wanted) {
            const auto it = box_.tensors().find(name);
            check(it != box_.tensors().end(), "tensor " + name + " is missing");
            check(it->second.shape == shape, "tensor " + name + " has shape " +
                                                 json(it->second.shape).dump() + ", expected " +
                                                 json(shape).dump());
        }
        check(box_.tensors().size() == wanted.size(),
              "the file has tensors that MLPLOB does not use");
    }

    Container box_;
    Config config_;
    std::vector<std::string> features_;
    std::vector<float> mean_, std_;
    std::string trained_on_;
};

}  // namespace qb::model
