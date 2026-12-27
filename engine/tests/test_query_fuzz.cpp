// Runs the fuzz target without libFuzzer: valid plans, damaged in many small
// ways. The target stops the program if anything but a refusal comes out.
#include <gtest/gtest.h>

#include "../fuzz/fuzz_plan.cpp"

namespace {
TEST(QueryFuzz, DamagedPlansAreRefusedOrRun) {
    static constexpr std::string_view kPieces[] = {"\"",
                                                   "[",
                                                   "]",
                                                   "{",
                                                   "}",
                                                   ",",
                                                   ":",
                                                   "null",
                                                   "true",
                                                   "-1",
                                                   "1e308",
                                                   "1e999",
                                                   "-0.0",
                                                   "[[[[[[",
                                                   "\\u0000",
                                                   "\"all\"",
                                                   "quote",
                                                   "\"seq\"",
                                                   "\"twavg\"",
                                                   "\"24:00\"",
                                                   "bucket:",
                                                   "\"cross\"",
                                                   "\"in\"",
                                                   "9223372036854775807",
                                                   "18446744073709551616"};
    std::mt19937_64 rng(1);
    const auto catalog = catalog_of(util::random_db(3));
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(rng() % n); };
    for (int i = 0; i < 30'000; ++i) {
        std::string text = util::random_plan(rng, catalog).dump();
        for (std::size_t k = below(4); k > 0; --k) {
            const std::size_t at = below(text.size()),
                              n = below(std::min<std::size_t>(12, text.size() - at));
            switch (below(5)) {
                case 0: text[at] = static_cast<char>(rng()); break;
                case 1: text.erase(at, n); break;
                case 2: text.insert(at, kPieces[below(std::size(kPieces))]); break;
                case 3: text.replace(at, n, kPieces[below(std::size(kPieces))]); break;
                default: text.insert(at, text.substr(below(text.size()), 20));
            }
            if (text.empty()) break;
        }
        LLVMFuzzerTestOneInput(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    }
}
}  // namespace
