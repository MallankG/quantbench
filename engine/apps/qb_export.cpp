// Writes one table of one stock as plain numbers, one file per column: 64-bit,
// little-endian. This is how other databases get the same rows for the race.
#include <fstream>
#include <iostream>

#include "qb/query/options.hpp"
#include "qb/tickdb/database.hpp"

int main(int argc, char** argv) try {
    const qb::query::Options args(argc, argv, "Writes one table of one stock as plain 64-bit numbers.",
                                  {{"db", {"", "folder of the database"}},
                                   {"day", {"", "such as 2025-12-08"}},
                                   {"symbol", {"", "the stock"}},
                                   {"table", {"", "events, quotes or trades"}},
                                   {"out", {"", "folder that exists; <column>.i64 files go into it"}}});
    const qb::Database db(args.text("db"));
    const qb::Table& table = db.table(args.text("day"), args.text("symbol"), args.text("table"));
    std::vector<std::int64_t> values(qb::kBlockRows + qb::kDecodeSlack);
    for (std::size_t c = 0; c < table.columns().size(); ++c) {
        std::ofstream out(args.text("out") + "/" + table.columns()[c].name + ".i64", std::ios::binary);
        for (std::size_t b = 0; b < table.blocks(); ++b) {
            const std::uint32_t rows = table.decode(static_cast<int>(c), b, values.data());
            out.write(reinterpret_cast<const char*>(values.data()), static_cast<std::streamsize>(rows * sizeof(std::int64_t)));
        }
        if (!out.flush()) throw std::runtime_error("cannot write to " + args.text("out"));
    }
    std::cout << table.rows() << '\n';
} catch (const std::exception& e) {
    std::cerr << "qb_export: " << e.what() << '\n';
    return 1;
}
