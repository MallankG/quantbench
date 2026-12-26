// Turns one day of Nasdaq's ITCH file into the tick database, or proves that an
// earlier run did it without losing anything.
//   qb_ingest --file X.itch --db DIR --day 2025-12-08
//   qb_ingest --file X.itch --db DIR --day 2025-12-08 --verify [--full-every 64]
#include <chrono>
#include <cstdio>
#include <map>

#include "qb/tickdb/verify.hpp"

namespace {
using namespace qb;

struct Options {
    std::string file, db, day;
    bool verify = false;
    std::string full_every = "64";  // see DayVerifier
};
[[noreturn]] void usage(const std::string& problem) {
    std::fprintf(stderr,
                 "%s\nusage: qb_ingest --file X.itch --db DIR --day YYYY-MM-DD "
                 "[--verify [--full-every N]]\n",
                 problem.c_str());
    std::exit(2);
}
Options read_options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string name = argv[i];
        std::string* to = name == "--file" ? &o.file : name == "--db" ? &o.db
                          : name == "--day" ? &o.day : name == "--full-every" ? &o.full_every : nullptr;
        if (name == "--verify") o.verify = true;
        else if (!to) usage("unknown option " + name);
        else if (++i == argc) usage(name + " needs a value");
        else *to = argv[i];
    }
    if (std::atoi(o.full_every.c_str()) < 1) usage("--full-every needs a number from 1 up");
    if (o.file.empty() || o.db.empty() || o.day.empty()) usage("--file, --db and --day are needed");
    return o;
}

double seconds_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
double count(std::uint64_t n) { return static_cast<double>(n); }

int ingest(const Options& o) {
    const auto start = std::chrono::steady_clock::now();
    const MappedFile file(o.file);
    file.will_read_in_order();
    DayWriter writer(o.db, o.day);
    std::map<le::SymbolId, std::string> names{{0, std::string(kMarketSymbol)}};
    ItchDecoder decoder([&](le::SymbolId s, const Event& e) { writer.append(names.at(s), e); },
                        [&](le::SymbolId s, const std::string& name) { names[s] = name; });
    const std::size_t used = decoder.buffer(file.data(), file.size());
    const ItchCounts& c = decoder.counts();
    if (used != file.size() || c.bad != 0) {
        std::fprintf(stderr, "%s: %.0f unreadable messages, %zu bytes left over. Nothing written.\n",
                     o.file.c_str(), count(c.bad), file.size() - used);
        return 1;
    }
    const DayReport r = writer.finish();
    const double s = seconds_since(start);
    std::printf("%s: %.0f messages, %.0f events, %.0f quotes, %.0f trades, %zu stocks\n",
                o.day.c_str(), count(c.messages), count(r.events), count(r.quotes),
                count(r.trades), r.symbols);
    std::printf("  %.1f MB on disk, %.1f MB in the file (%.2f times smaller)\n",
                count(r.bytes) / 1e6, count(file.size()) / 1e6, count(file.size()) / count(r.bytes));
    std::printf("  %.1f s, %.2f million messages per second\n", s, count(c.messages) / 1e6 / s);
    if (!r.clean) std::printf("  WARNING: some events did not fit their book. Do not trust the quotes.\n");
    return r.clean ? 0 : 1;
}

int verify(const Options& o) {
    const auto start = std::chrono::steady_clock::now();
    const MappedFile file(o.file);
    file.will_read_in_order();
    const Database db(o.db);
    const VerifyReport r =
        DayVerifier(db, o.day, WriterOptions{}.max_orders,
                    static_cast<std::uint64_t>(std::atoi(o.full_every.c_str())))
            .run(file.data(), file.size());
    std::printf("%s: the same as the file. %.0f messages; %.0f events, %.0f quotes and %.0f trades "
                "equal in every column\n",
                o.day.c_str(), count(r.messages), count(r.events), count(r.quotes), count(r.trades));
    std::printf("  best prices and changed levels equal after %.0f book changes; all levels of the "
                "side after %.0f of them (%.0f levels); every order in a book %.0f times. %.0f s\n",
                count(r.changes_compared), count(r.sides_compared), count(r.levels_compared),
                count(r.books_compared), seconds_since(start));
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    const Options o = read_options(argc, argv);
    try {
        return o.verify ? verify(o) : ingest(o);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
