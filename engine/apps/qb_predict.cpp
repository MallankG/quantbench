// Runs a price-move model.
//   qb_predict MODEL.qbm --check=ANSWERS.qbv              compare with PyTorch's answers
//   qb_predict MODEL.qbm DAY.itch|demo:SEED:MINUTES SYMBOL TIME   one prediction
#include <cstdio>

#include "qb/flow/day_source.hpp"
#include "qb/model/predictor.hpp"
#include "qb/model/vectors.hpp"

namespace {
using namespace qb::model;

std::size_t largest(std::span<const float, 3> p) {
    return static_cast<std::size_t>(std::ranges::max_element(p) - p.begin());
}

// Prints JSON. Fails when one decision differs, or one bit between group sizes.
int compare(const ModelFile& file, const TestVectors& answers) {
    constexpr std::size_t kGroup = 64;
    Runner<> one(file), many(file, kGroup);
    const std::size_t size = one.input_size(), n = answers.size();
    std::vector<float> x(n * size);
    for (std::size_t i = 0; i < n; ++i) normalise(file, answers.window(i), &x[i * size]);

    std::vector<Probabilities> alone(n), grouped(n);
    for (std::size_t i = 0; i < n; ++i) alone[i] = one.predict(std::span(x).subspan(i * size, size));
    for (std::size_t i = 0; i < n; i += kGroup) {
        const std::size_t k = std::min(kGroup, n - i);
        many.predict(std::span(x).subspan(i * size, k * size), std::span(grouped).subspan(i, k));
    }
    std::size_t same = 0, same_bits = 0;
    float furthest = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto want = answers.probabilities(i);
        same += largest(alone[i]) == largest(want);
        same_bits += alone[i] == grouped[i];
        for (std::size_t k = 0; k < 3; ++k)
            furthest = std::max(furthest, std::abs(alone[i][k] - want[k]));
    }
    std::printf("%s\n", json{{"windows", n},
                             {"same_decision", same},
                             {"largest_difference", furthest},
                             {"group", kGroup},
                             {"same_bits_in_groups", same_bits}}
                            .dump()
                            .c_str());
    return same == n && same_bits == n ? 0 : 1;
}

int predict_at(const ModelFile& file, const std::string& day, const std::string& symbol,
               const std::string& time) {
    std::uint64_t until = 0;
    if (!qb::parse_time(time, until)) throw std::invalid_argument("write the time as 10:30 or 10:30:15");
    const qb::DaySource source(day, false);
    PredictorOptions options;
    if (day.starts_with("demo:")) options.from = 0;  // made-up days start at 09:30 and are short
    Predictor predictor(file, options);
    std::uint16_t locate = 0;
    qb::ItchDecoder decoder(
        [&](le::SymbolId s, const qb::Event& e) {
            if (s == locate && s != 0 && e.ts <= until) predictor.on_event(e);
        },
        [&](le::SymbolId s, const std::string& name) {
            if (name == symbol) locate = s;
        });
    decoder.buffer(source.data(), source.size());
    if (locate == 0) throw std::invalid_argument("no stock " + symbol + " in this day");
    const Probabilities p = predictor.predict();
    std::printf("%s at %s, after %llu rows: up %.1f%%, flat %.1f%%, down %.1f%%\n", symbol.c_str(),
                time.c_str(), static_cast<unsigned long long>(predictor.rows()), 100 * double{p[0]},
                100 * double{p[1]}, 100 * double{p[2]});
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string> args(argv + 1, argv + argc);
    try {
        if (args.size() == 2 && args[1].starts_with("--check=")) {
            const ModelFile file = ModelFile::load(args[0]);
            return compare(file, TestVectors::load(args[1].substr(8), file.config()));
        }
        if (args.size() == 4) return predict_at(ModelFile::load(args[0]), args[1], args[2], args[3]);
        std::fprintf(stderr,
                     "usage: qb_predict MODEL.qbm --check=ANSWERS.qbv\n"
                     "       qb_predict MODEL.qbm DAY.itch|demo:SEED:MINUTES SYMBOL TIME\n");
        return 2;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qb_predict: %s\n", e.what());
        return 1;
    }
}
