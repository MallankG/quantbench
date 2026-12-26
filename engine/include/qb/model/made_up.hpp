#pragma once
// A model file with random weights, for tests, the fuzzer and the benchmark. It
// predicts nothing, but it has the right shapes and takes the same time.
#include <cstring>
#include <random>
#include <vector>

#include "qb/model/model_file.hpp"

namespace qb::model {

inline std::vector<std::uint8_t> write_file(const json& header, const std::vector<float>& area) {
    const std::string text = header.dump();
    const auto length = static_cast<std::uint32_t>(text.size());
    std::vector<std::uint8_t> file((8 + text.size() + 63) / 64 * 64 + area.size() * sizeof(float));
    std::memcpy(file.data(), "QBM1", 4);
    std::memcpy(file.data() + 4, &length, 4);
    std::memcpy(file.data() + 8, text.data(), text.size());
    if (!area.empty())
        std::memcpy(file.data() + file.size() - area.size() * sizeof(float), area.data(),
                    area.size() * sizeof(float));
    return file;
}

struct MadeUp {
    json header;
    std::vector<float> area;
    std::vector<std::uint8_t> file() const { return write_file(header, area); }
};
inline MadeUp make_model(const Config& c, std::uint64_t seed) {
    std::mt19937_64 random(seed);
    std::normal_distribution<float> normal(0.0F, 1.0F);
    MadeUp m;
    json tensors = json::array();
    for (const auto& [name, shape] : tensors_of(c)) {
        tensors.push_back({{"name", name}, {"shape", shape}, {"offset", m.area.size() * 4}});
        // Weights about as big as after training: sums keep a spread near 1.
        const float size =
            shape.size() == 2 ? 1.0F / std::sqrt(static_cast<float>(shape[1])) : 1.0F;
        const std::size_t count = shape.size() == 2 ? shape[0] * shape[1] : shape[0];
        const bool mixing = shape == Shape{1};
        // The two mixing weights of BiN stay at 0.5, where training starts. At or below
        // zero they would switch the input off, and every window would look the same.
        for (std::size_t i = 0; i < count; ++i)
            m.area.push_back(mixing ? 0.5F : size * normal(random));
        m.area.resize((m.area.size() + 15) / 16 * 16);
    }
    std::vector<std::string> names;
    for (std::size_t i = 0; i < c.features; ++i) names.push_back("f" + std::to_string(i));
    m.header = {{"arch", "mlplob"},
                {"version", 1},
                {"config",
                 {{"window", c.window},
                  {"features", c.features},
                  {"hidden", c.hidden},
                  {"blocks", c.blocks}}},
                {"features", names},
                {"normalize",
                 {{"mean", std::vector<float>(c.features, 0.0)},
                  {"std", std::vector<float>(c.features, 1.0)}}},
                {"tensors", tensors},
                {"trained_on", "nothing: random weights"},
                {"labels", {"up", "flat", "down"}}};
    return m;
}

}  // namespace qb::model
