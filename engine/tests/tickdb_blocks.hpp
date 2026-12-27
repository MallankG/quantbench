#pragma once
// Blocks of numbers with very different habits, for the codec tests.
#include <cstdint>
#include <limits>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace qb::test {

using Values = std::vector<std::int64_t>;
inline constexpr std::int64_t kLow = std::numeric_limits<std::int64_t>::min();
inline constexpr std::int64_t kHigh = std::numeric_limits<std::int64_t>::max();

inline std::vector<std::pair<std::string, Values>> make_blocks(std::size_t n, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    const auto below = [&](std::int64_t k) {
        return static_cast<std::int64_t>(rng() % static_cast<std::uint64_t>(k));
    };
    std::vector<std::pair<std::string, Values>> out;
    const auto add = [&](std::string name, auto&& value) {
        Values v(n);
        for (std::size_t i = 0; i < n; ++i) v[i] = value(static_cast<std::int64_t>(i));
        out.emplace_back(std::move(name), std::move(v));
    };
    add("zeros", [](auto) { return 0; });
    add("lowest", [](auto) { return kLow; });
    add("highest", [](auto) { return kHigh; });
    add("low and high in turn", [](auto i) { return i % 2 ? kLow : kHigh; });
    add("extremes among small", [&](auto) {
        const auto k = below(100);
        return k == 0 ? kLow : k == 1 ? kHigh : k == 2 ? kLow / 2 : k - 50;
    });
    add("extremes among cents", [&](auto) {
        const auto k = below(300);
        return k == 0 ? kLow : k == 1 ? kHigh : k == 2 ? kHigh / 100 * 100 : k * 100;
    });
    add("any 64 bits", [&](auto) { return static_cast<std::int64_t>(rng()); });
    for (const int bits : {1, 2, 7, 8, 13, 31, 32, 33, 50, 63})
        add(std::to_string(bits) + " bits",
            [&](auto) { return static_cast<std::int64_t>(rng() >> (64 - bits)) - 5; });
    add("a counter", [](auto i) { return 1'000'000 + i; });
    add("counting down", [](auto i) { return -3 * i; });
    std::int64_t at = 34'200'000'000'000;
    add("times", [&](auto) { return at += below(1000) == 0 ? below(5'000'000'000) : below(20'000); });
    std::int64_t price = 1'874'200;
    add("prices", [&](auto) {
        price += 100 * (below(3) - 1);
        return below(50) == 0 ? price + below(100) : price;
    });
    add("prices or nothing", [&](auto) { return below(3) == 0 ? 0 : 1'874'200 + 100 * below(4096); });
    add("one in a thousand", [&](auto) { return below(1000) == 0 ? below(1'000'000'000) : 0; });
    add("few values", [&](auto) {
        static constexpr std::int64_t sizes[] = {100, 100, 100, 1, 200, 300, 5'000, 1'000'000'007};
        return sizes[below(8)];
    });
    add("1,024 values", [&](auto) { return below(1024) * 1'000'003; });
    add("1,025 values", [&](auto i) { return (i % 1025) * 1'000'003; });
    add("a step up", [&](auto i) { return i * 2 < static_cast<std::int64_t>(n) ? 7 : 1'000'000; });
    return out;
}

}  // namespace qb::test
