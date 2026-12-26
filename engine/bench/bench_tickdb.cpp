// What a stored day costs and how fast it comes back, on one core.
//   bench_tickdb DB DAY FILE.itch PLAIN.qbt OUT.json
// FILE.itch is the day's raw file: for the sizes, and to measure writing.
// PLAIN.qbt is where the busiest stock's events go without compression, to
// compare with. It stays there for bench_tickdb_zstd.py.
#include <filesystem>
#include <map>

#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/database.hpp"
#include "tickdb_results.hpp"

namespace {
using namespace qb;
namespace fs = std::filesystem;
constexpr int kRuns = 7;
double count(std::uint64_t n) { return static_cast<double>(n); }

// Next to the database, because /tmp may be in memory and this measures a disk.
class WorkFolder {
public:
    explicit WorkFolder(const std::string& db) : path_(db + "/.bench") {
        fs::remove_all(path_);
        fs::create_directory(path_);
    }
    ~WorkFolder() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const std::string& path() const { return path_; }

private:
    std::string path_;
};

double scan_rate(const std::string& path, bool cold) {
    std::uint64_t rows = 0, sum = 0;
    std::vector<double> times;
    for (int i = 0; i < kRuns; ++i) {
        if (cold) ::posix_fadvise(Fd::open(path, O_RDONLY).get(), 0, 0, POSIX_FADV_DONTNEED);
        times.push_back(bench::seconds([&] {
            const Table t(path);
            rows = t.rows();
            for (TableCursor c(t); !c.done(); c.next()) {
                const Event e = event_at(c.columns(), c.row());
                sum += e.seq ^ e.order_id ^ e.qty ^ static_cast<std::uint64_t>(e.price);
            }
        }));
    }
    volatile std::uint64_t used = sum;  // or the compiler would skip the work
    (void)used;
    return count(rows) / 1e6 / bench::median(times);
}

void run(const std::string& root, const std::string& day, const std::string& itch,
         const std::string& plain, const std::string& out) {
    const Database db(root);
    bench::Results results("compression", "20 stocks of " + day, "one core, table already in memory "
                           "unless it says cold; decoding: fastest of 7; scans: median of 7");
    std::uint64_t events = 0, event_bytes = 0, all_bytes = 0;
    std::string busiest;
    std::map<std::string, std::uint64_t> column_bytes;
    for (const std::string& s : db.symbols(day)) {
        const Table& t = db.table(day, s, "events");
        if (busiest.empty() || t.rows() > db.table(day, busiest, "events").rows()) busiest = s;
        events += t.rows(), event_bytes += t.file_bytes();
        all_bytes += t.file_bytes() + db.table(day, s, "quotes").file_bytes() +
                     db.table(day, s, "trades").file_bytes();
        for (std::size_t c = 0; c < kEventColumns.size(); ++c)
            for (std::size_t b = 0; b < t.blocks(); ++b)
                column_bytes[std::string(kEventColumns[c])] += t.packed_bytes(static_cast<int>(c), b);
    }
    const MappedFile raw(itch);
    results.add("size-events", "All ten columns of an event", "size", "bytes per event", "lower",
                count(event_bytes) / count(events), "80 as plain int64");
    results.add("size-day", "The raw file against the whole day in the database", "ratio", "times smaller",
                "higher", count(raw.size()) / count(all_bytes),
                "the database also holds quotes and trades, which the raw file does not");
    for (const auto name : kEventColumns)
        results.add("size-column-" + std::string(name), "events." + std::string(name), "size",
                    "bytes per event", "lower", count(column_bytes[std::string(name)]) / count(events));

    const Table& t = db.table(day, busiest, "events");
    results.add("size-one-stock", "All ten columns of an event, " + busiest + " only", "size",
                "bytes per event", "lower", count(t.file_bytes()) / count(t.rows()), "our codecs");
    std::vector<std::int64_t> v(kBlockRows + kDecodeSlack);
    double all_columns = 0;
    for (std::size_t c = 0; c < kEventColumns.size(); ++c) {
        const double s = bench::best_seconds(kRuns, [&] {
            for (std::size_t b = 0; b < t.blocks(); ++b) t.decode(static_cast<int>(c), b, v.data());
        });
        all_columns += s;
        results.add("decode-" + std::string(kEventColumns[c]),
                    "Decoding events." + std::string(kEventColumns[c]) + " of " + busiest,
                    "decoding speed", "billion values/s", "higher", count(t.rows()) / 1e9 / s);
    }
    results.add("decode-all", "Decoding all ten columns of " + busiest, "decoding speed",
                "million rows/s", "higher", count(t.rows()) / 1e6 / all_columns);

    fs::remove(plain);
    {
        TableWriter w(plain, kEventColumns, false);
        for (TableCursor c(t); !c.done(); c.next()) w.append(to_row(event_at(c.columns(), c.row())));
        w.finish();
    }
    const std::string what = "Scanning every event of " + busiest;
    for (const bool cold : {false, true}) {
        const std::string id = cold ? "scan-cold-" : "scan-warm-", where = cold ? ", cold" : ", in memory";
        results.add(id + "packed", what + where + ": compressed", "scan speed", "million rows/s",
                    "higher", scan_rate(t.path(), cold));
        results.add(id + "plain", what + where + ": the simple version, plain int64", "scan speed",
                    "million rows/s", "higher", scan_rate(plain, cold));
    }

    const WorkFolder work(root);
    std::uint64_t messages = 0;
    const double writing = bench::seconds([&] {
        DayWriter writer(work.path(), day);
        std::map<le::SymbolId, std::string> names{{0, std::string(kMarketSymbol)}};
        ItchDecoder decoder([&](le::SymbolId s, const Event& e) { writer.append(names.at(s), e); },
                            [&](le::SymbolId s, const std::string& name) { names[s] = name; });
        decoder.buffer(raw.data(), raw.size());
        messages = decoder.counts().messages;
        writer.finish();
    });
    results.add("ingest", "From the raw file to a finished day on disk", "writing speed",
                "million messages/s", "higher", count(messages) / 1e6 / writing,
                "one run; includes building every book, and waiting for the disk");
    results.save(out);
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 6) {
        std::fprintf(stderr, "usage: bench_tickdb DB DAY FILE.itch PLAIN.qbt OUT.json\n");
        return 2;
    }
    try {
        run(argv[1], argv[2], argv[3], argv[4], argv[5]);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
