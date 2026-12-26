// Damages valid blocks at random and gives them to the fuzz target. Build with
// -DQB_SANITIZE=address,undefined to catch a decoder that reads too far.
#include <gtest/gtest.h>

#include "../fuzz/fuzz_block.cpp"
#include "tickdb_blocks.hpp"

namespace {

void run(std::uint8_t which, std::size_t rows, const std::vector<std::uint8_t>& body) {
    std::vector<std::uint8_t> input{which, static_cast<std::uint8_t>((rows - 1) & 0xFF),
                                    static_cast<std::uint8_t>((rows - 1) >> 8)};
    input.insert(input.end(), body.begin(), body.end());
    LLVMFuzzerTestOneInput(input.data(), input.size());
}
void damage(std::vector<std::uint8_t>& b, std::mt19937_64& rng) {
    if (b.empty()) return;
    for (auto n = 1 + rng() % 4; n > 0; --n) {
        // Often near the front, where the headers are.
        const std::size_t at = rng() % 2 ? rng() % b.size() : rng() % std::min<std::size_t>(b.size(), 64);
        b[at] = static_cast<std::uint8_t>(rng() % 3 == 0 ? 0xFF : rng());
    }
    if (rng() % 8 == 0) b.resize(rng() % (b.size() + 16));
}

TEST(Fuzz, DamagedColumns) {
    std::mt19937_64 rng(7);
    for (const std::size_t rows : {5U, 256U, 700U, 3000U})
        for (const auto& [name, v] : test::make_blocks(rows, rows)) {
            codec::Bytes good;
            codec::Encoder<> encoder;
            encoder.encode(v, good);
            run(0, rows, good);
            for (int i = 0; i < 300; ++i) {
                auto bad = good;
                damage(bad, rng);
                run(0, rng() % 10 == 0 ? 1 + rng() % 65'536 : rows, bad);
            }
        }
}
TEST(Fuzz, DamagedOrderIds) {
    std::mt19937_64 rng(8);
    const std::size_t rows = 2000;
    std::vector<std::uint8_t> types(rows);
    Values type(rows), id(rows), aux(rows);
    for (std::size_t i = 0; i < rows; ++i) {
        const std::uint8_t t = types[i] = static_cast<std::uint8_t>(1 + rng() % 6);
        type[i] = t;
        id[i] = static_cast<std::int64_t>(t == 1 ? 1000 + i : 900 + rng() % (i + 100));
        aux[i] = t == 6 ? static_cast<std::int64_t>(1000 + i) : 0;
    }
    order_ids::Encoder<> encoder;
    codec::Bytes ids, aux_bytes;
    ASSERT_TRUE(encoder.encode(type, id, aux, ids, aux_bytes));
    for (int i = 0; i < 20'000; ++i) {
        auto bad = ids;
        damage(bad, rng);
        bad.insert(bad.begin(), types.begin(), types.end());
        run(1, rows, bad);
    }
}
TEST(Fuzz, AnyBytes) {
    std::mt19937_64 rng(9);
    for (int i = 0; i < 20'000; ++i) {
        std::vector<std::uint8_t> bytes(rng() % 600);
        for (auto& b : bytes) b = static_cast<std::uint8_t>(rng());
        if (!bytes.empty()) bytes[0] %= 9;
        run(static_cast<std::uint8_t>(i % 3), 1 + rng() % 400, bytes);
    }
}
}  // namespace
