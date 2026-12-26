// What single design choices of the query engine are worth. Prints JSON, which
// python/db_race puts into results/database.json.
#include <iostream>
#include <random>
#include <tuple>

#include "qb/query/engine.hpp"
#include "qb/query/options.hpp"
#include "qb/query/reference.hpp"
#include "qb/tickdb/database.hpp"

namespace {
using namespace qb::query;
using nlohmann::json;

template <class Work>
double median_ms(int runs, Work&& work) {
    std::vector<double> times;
    work();  // warm
    for (int i = 0; i < runs; ++i) {
        const auto start = std::chrono::steady_clock::now();
        work();
        times.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                .count());
    }
    std::sort(times.begin(), times.end());
    return times[times.size() / 2];
}
}  // namespace

int main(int argc, char** argv) try {
    const Options args(argc, argv, "Measures single design choices of the query engine.",
                       {{"db", {"", "folder of the database"}},
                        {"day", {"2025-12-08", "the day to use"}},
                        {"symbol", {"AAPL", "for the comparison with the simple engine"}}});
    const qb::Database db(args.text("db"));
    const Catalog catalog = catalog_of(db);
    Pool pool(4);
    json out = json::array();
    const auto add = [&](const std::string& id, const std::string& name, double value,
                         const char* unit, const std::string& settings) {
        out.push_back(
            {{"id", id}, {"name", name}, {"value", value}, {"unit", unit}, {"settings", settings}});
    };

    // 1. The fast engine against rows, maps and plain loops.
    const std::string& symbol = args.text("symbol");
    const Plan minutes =
        parse_plan(json{{"table", "trades"},
                        {"day", args.text("day")},
                        {"symbol", symbol},
                        {"group_by", {"bucket:1m"}},
                        {"select", {{{"fn", "vwap"}}, {{"fn", "sum"}, {"col", "qty"}}}}},
                   catalog);
    add("engine-fast-1t", "VWAP and volume per minute of one stock's day: the engine",
        median_ms(9, [&] { run(db, minutes, pool); }), "ms",
        symbol + ", 1 thread, warm, median of 9");
    add("engine-simple-1t", "VWAP and volume per minute of one stock's day: the simple version",
        median_ms(3, [&] { run_reference(db, minutes); }), "ms",
        symbol + ", 1 thread, warm, median of 3, row by row with std::map, reads all columns");

    // 2. Taking blocks from busy threads against an even split. All stocks: some
    // blocks cost much more than others, because only a part of the day matches.
    const Plan uneven =
        parse_plan(json{{"table", "events"},
                        {"day", args.text("day")},
                        {"symbol", "all"},
                        {"group_by", {"bucket:1m", "type"}},
                        {"where", {{{"col", "price"}, {"op", ">"}, {"value", 100}}}},
                        {"select", {{{"fn", "count"}}, {{"fn", "avg"}, {"col", "price"}}}},
                        {"limit", 1000}},
                   catalog);
    for (const auto& [split, name, id] :
         {std::tuple{Split::Steal, "threads take blocks from busy ones", "steal"},
          std::tuple{Split::Even, "blocks split evenly", "even"}})
        add(std::string("engine-") + id + "-4t", std::string("Uneven work on 4 threads: ") + name,
            median_ms(9, [&, how = split] { run(db, uneven, pool, {.threads = 4, .split = how}); }),
            "ms", "events of all stocks above 100 dollars, per minute and type, median of 9");

    // 3. Picking rows, by how many of them match.
    std::mt19937_64 rng(1);
    std::vector<std::int64_t> values(kBatch);
    for (auto& v : values) v = static_cast<std::int64_t>(rng() % 100);
    std::vector<std::uint32_t> places(kBatch + 4);
    for (const int percent : {1, 50, 99}) {
        std::uint32_t sink = 0;
        const auto per_value = [&](auto&& select) {
            constexpr int kRounds = 20'000;
            return median_ms(9,
                             [&] {
                                 for (int r = 0; r < kRounds; ++r)
                                     sink += select(values.data(), kBatch, 0, percent - 1,
                                                    places.data());
                             }) *
                   1e6 / kRounds / kBatch;
        };
        const std::string part = std::to_string(percent);
        const double loop = per_value(kernel::select_range_scalar),
                     simd = per_value(kernel::select_range);
        if (sink == 0) throw std::logic_error("nothing was selected");
        add("select-loop-" + part, "Pick the " + part + "% of rows that match: plain loop", loop,
            "ns", "per value, batch of 2,048, no branch on the data");
        add("select-simd-" + part, "Pick the " + part + "% of rows that match: AVX2", simd, "ns",
            "per value, batch of 2,048, four values at a time");
    }
    std::cout << out.dump(1) << '\n';
} catch (const std::exception& e) {
    std::cerr << "bench_query: " << e.what() << '\n';
    return 1;
}
