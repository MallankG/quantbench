// Asks a tick database one question and prints the answer.
//
//   qb_query --db DIR --plan plan.json --table
//   echo '{"table": "trades", ...}' | qb_query --db DIR --plan -
#include <fstream>
#include <iostream>
#include <iterator>

#include "qb/query/describe.hpp"
#include "qb/query/engine.hpp"
#include "qb/query/options.hpp"
#include "qb/tickdb/database.hpp"

namespace {
using namespace qb::query;

std::string read_plan(const std::string& name) {
    std::ifstream file;
    if (name != "-") {
        file.open(name);
        if (!file) throw std::runtime_error("cannot open " + name);
    }
    std::istream& in = name == "-" ? std::cin : file;
    // One byte more than allowed, so that a plan that is too long is noticed.
    std::string text(Limits{}.bytes + 1, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
}
}  // namespace

int main(int argc, char** argv) try {
    const Options args(argc, argv,
                       "Asks a tick database one question. The plan's language is in "
                       "docs/CONTRACTS.md, section 3.",
                       {{"db", {"", "folder of the database"}},
                        {"plan", {"", "file with the plan, or - for standard input"}},
                        {"table", {"", "print a table for people instead of JSON", true}},
                        {"schema", {"", "print the tables, columns, days and stocks", true}},
                        {"threads", {"1", "threads to use"}},
                        {"max-rows", {"1000", "the most rows that a plan may ask for"}},
                        {"repeat", {"1", "run it this often and add all times to the answer"}}});
    if (!args.on("db")) throw std::invalid_argument("--db is needed");
    const qb::Database db(args.text("db"));
    const Catalog catalog = catalog_of(db);
    if (args.on("schema")) {
        std::cout << describe(catalog).dump(1) << '\n';
        return 0;
    }
    if (!args.on("plan")) throw std::invalid_argument("--plan is needed");
    const std::string text = read_plan(args.text("plan"));
    Limits limits;
    limits.rows = args.number("max-rows");
    const auto threads =
        static_cast<unsigned>(std::clamp<std::uint64_t>(args.number("threads"), 1, 64));
    Pool pool(threads);
    std::vector<double> times;
    for (std::uint64_t left = std::max<std::uint64_t>(args.number("repeat"), 1); left > 0; --left) {
        const auto start = std::chrono::steady_clock::now();
        const Plan plan = parse_plan_text(text, catalog, limits);
        const Result result = run(db, plan, pool, {.threads = threads});
        times.push_back(
            std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
                .count());
        if (left > 1) continue;
        if (args.on("table")) {
            print_table(std::cout, result);
            for (const std::string& note : result.notes) std::cout << "note: " << note << '\n';
            std::cerr << result.stats.rows_scanned << " rows read, " << result.stats.blocks_skipped
                      << " blocks skipped, " << result.stats.micros << " microseconds\n";
        } else {
            nlohmann::json out = to_json(result, plan);
            if (times.size() > 1) out["stats"]["all_micros"] = times;
            std::cout << out.dump() << '\n';
        }
    }
} catch (const Refusal& e) {
    std::cout << to_json(e).dump() << '\n';
    return 1;
} catch (const std::exception& e) {
    std::cerr << "qb_query: " << e.what() << '\n';
    return 2;
}
