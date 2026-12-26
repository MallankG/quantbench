// What is in a database, and what each column costs.
//   qb_inspect DIR                       days, stocks and rows
//   qb_inspect DIR 2025-12-08            bytes per column, over all stocks
//   qb_inspect DIR 2025-12-08 AAPL       the same for one stock
#include <cstdio>
#include <map>

#include "qb/tickdb/database.hpp"

namespace {
using namespace qb;
constexpr const char* kTableNames[] = {"events", "quotes", "trades"};

struct ColumnCost {
    std::uint64_t bytes = 0;
    std::map<std::string, std::size_t> kinds;  // how its blocks are stored
};

void print_overview(const Database& db) {
    std::printf("%-12s %7s %14s %14s %14s %10s\n", "day", "stocks", "events", "quotes", "trades",
                "MB");
    for (const std::string& day : db.days()) {
        std::uint64_t rows[3] = {}, bytes = 0;
        for (const std::string& symbol : db.symbols(day))
            for (std::size_t t = 0; t < 3; ++t) {
                const Table& table = db.table(day, symbol, kTableNames[t]);
                rows[t] += table.rows(), bytes += table.file_bytes();
            }
        std::printf("%-12s %7zu %14llu %14llu %14llu %10.1f\n", day.c_str(),
                    db.symbols(day).size(), static_cast<unsigned long long>(rows[0]),
                    static_cast<unsigned long long>(rows[1]),
                    static_cast<unsigned long long>(rows[2]), static_cast<double>(bytes) / 1e6);
    }
}

void print_costs(const Database& db, const std::string& day, const std::vector<std::string>& symbols) {
    for (const char* name : kTableNames) {
        std::vector<std::string> order;
        std::map<std::string, ColumnCost> costs;
        std::uint64_t rows = 0, file_bytes = 0;
        for (const std::string& symbol : symbols) {
            const Table& t = db.table(day, symbol, name);
            rows += t.rows(), file_bytes += t.file_bytes();
            if (order.empty())
                for (const ColumnInfo& c : t.columns()) order.push_back(c.name);
            for (int c = 0; c < static_cast<int>(t.columns().size()); ++c)
                for (std::size_t b = 0; b < t.blocks(); ++b) {
                    ColumnCost& cost = costs[t.columns()[static_cast<std::size_t>(c)].name];
                    cost.bytes += t.packed_bytes(c, b);
                    ++cost.kinds[codec::kind_name(t.kind(c, b))];
                }
        }
        const double n = static_cast<double>(std::max<std::uint64_t>(rows, 1));
        std::printf("\n%s: %llu rows, %.1f MB, %.3f bytes per row (as plain int64: %zu)\n", name,
                    static_cast<unsigned long long>(rows), static_cast<double>(file_bytes) / 1e6,
                    static_cast<double>(file_bytes) / n, order.size() * 8);
        for (const std::string& c : order) {
            std::printf("  %-10s %7.3f bytes  %7.2f bits  ", c.c_str(),
                        static_cast<double>(costs[c].bytes) / n,
                        static_cast<double>(costs[c].bytes) * 8 / n);
            for (const auto& [kind, blocks] : costs[c].kinds)
                std::printf(" %s x%zu", kind.c_str(), blocks);
            std::printf("\n");
        }
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 4) {
        std::fprintf(stderr, "usage: qb_inspect DIR [DAY [SYMBOL]]\n");
        return 2;
    }
    try {
        const Database db(argv[1]);
        if (argc == 2) print_overview(db);
        else print_costs(db, argv[2], argc == 4 ? std::vector<std::string>{argv[3]} : db.symbols(argv[2]));
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
