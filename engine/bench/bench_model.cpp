// How long one prediction takes, on one thread, for the plain version and for each
// kind of SIMD. scripts/bench_model.sh runs this next to PyTorch.
//   bench_model MODEL.qbm ANSWERS.qbv [predictions=5000] [cpu=1]
// Prints one line of JSON.
#include <cstdio>
#include <cstdlib>

#include "le/common/clock.hpp"
#include "le/common/thread.hpp"
#include "qb/model/memory_counter.hpp"
#include "qb/model/predictor.hpp"
#include "qb/model/reference.hpp"
#include "qb/model/vectors.hpp"

namespace {
using namespace qb::model;

// Times `runs` calls, each on the next window, after a short warm-up.
template <class R>
json measure(R& runner, const std::vector<std::vector<float>>& windows, std::size_t runs) {
    std::vector<double> micros;
    micros.reserve(runs);
    const double scale = le::ns_per_tick() / 1000.0;
    float sum = 0;  // printed, so that the compiler cannot leave the work out
    for (std::size_t i = 0; i < runs / 20 + 1; ++i)
        sum += runner.predict(windows[i % windows.size()])[0];
    const std::uint64_t before = g_memory_requests;
    for (std::size_t i = 0; i < runs; ++i) {
        const auto t = le::ticks_begin();
        sum += runner.predict(windows[i % windows.size()])[0];
        micros.push_back(static_cast<double>(le::ticks_end() - t) * scale);
    }
    const std::uint64_t taken = g_memory_requests - before;
    std::ranges::sort(micros);
    const auto at = [&](double q) {
        return micros[static_cast<std::size_t>(q * static_cast<double>(runs - 1))];
    };
    return {{"runs", runs},      {"p50", at(0.5)},           {"p99", at(0.99)},
            {"p999", at(0.999)}, {"memory_requests", taken}, {"checksum", sum}};
}

void run(const std::string& model, const std::string& answers, std::size_t runs) {
    const ModelFile file = ModelFile::load(model);
    const TestVectors vectors = TestVectors::load(answers, file.config());
    std::vector<std::vector<float>> windows;
    for (std::size_t i = 0; i < std::min<std::size_t>(vectors.size(), 32); ++i) {
        windows.emplace_back(file.config().window * file.config().features);
        normalise(file, vectors.window(i), windows.back().data());
    }
    json out;
    ReferenceRunner plain(file);
    out["plain"] = measure(plain, windows, std::max<std::size_t>(runs / 10, 1));  // slow, so fewer
    Runner<qb::simd::Avx2> avx2(file);
    out["AVX2"] = measure(avx2, windows, runs);
#if defined(__AVX512F__)
    Runner<qb::simd::Avx512> avx512(file);
    out["AVX-512"] = measure(avx512, windows, runs);
#endif
    std::printf("%s\n", out.dump().c_str());
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr,
                     "usage: bench_model MODEL.qbm ANSWERS.qbv [predictions=5000] [cpu=1]\n");
        return 2;
    }
    try {
        if (!le::pin_this_thread(argc > 4 ? std::atoi(argv[4]) : 1))
            std::fprintf(stderr, "bench_model: could not stay on one CPU\n");
        run(argv[1], argv[2], argc > 3 ? std::stoul(argv[3]) : 5'000);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "bench_model: %s\n", e.what());
        return 1;
    }
}
