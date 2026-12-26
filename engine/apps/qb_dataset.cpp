// Rows for the price-move models, one small binary file per stock.
//   qb_dataset DAY.itch|demo:SEED:MINUTES --out=FOLDER [--symbols=CSCO,INTC] [--every=10]
//              [--from=10:00] [--to=15:30] [--final]
//
// File: "QBS1", uint32 features, uint64 rows, then the rows as they are in
// memory (FlowRow: uint64 time, int32 best bid, int32 best ask, the features).
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "qb/flow/day_books.hpp"
#include "qb/flow/day_source.hpp"
#include "qb/flow/flow_rows.hpp"

namespace {

struct Options {
    std::string day, out;
    std::vector<std::string> symbols;
    std::uint32_t every = qb::kRowEvery;
    std::uint64_t from = 10 * 3600 * qb::kNanos, to = (15 * 3600 + 30 * 60) * qb::kNanos;
    bool final_run = false;
};

Options read_options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        bool ok = true;
        if (a.rfind("--out=", 0) == 0) o.out = a.substr(6);
        else if (a.rfind("--from=", 0) == 0) ok = qb::parse_time(a.substr(7), o.from);
        else if (a.rfind("--to=", 0) == 0) ok = qb::parse_time(a.substr(5), o.to);
        else if (a.rfind("--every=", 0) == 0)
            o.every = static_cast<std::uint32_t>(std::stoul(a.substr(8)));
        else if (a.rfind("--symbols=", 0) == 0) {
            std::istringstream list(a.substr(10));
            for (std::string s; std::getline(list, s, ',');) o.symbols.push_back(s);
        } else if (a == "--final") o.final_run = true;
        else if (a[0] != '-' && o.day.empty()) o.day = a;
        else ok = false;
        if (!ok) throw std::invalid_argument("cannot use " + a);
    }
    if (o.day.empty() || o.out.empty()) throw std::invalid_argument("name a day and --out=FOLDER");
    return o;
}

void write_rows(const std::filesystem::path& path, const std::vector<qb::FlowRow>& rows) {
    std::ofstream f(path, std::ios::binary);
    const auto put = [&](const void* p, std::size_t n) {
        f.write(static_cast<const char*>(p), static_cast<std::streamsize>(n));
    };
    const std::uint32_t features = qb::kRowFeatures;
    const std::uint64_t count = rows.size();
    put("QBS1", 4);
    put(&features, sizeof features);
    put(&count, sizeof count);
    put(rows.data(), rows.size() * sizeof(qb::FlowRow));
    f.close();
    if (!f) throw std::runtime_error("cannot write " + path.string());
}

void run(const Options& o) {
    const qb::DaySource day(o.day, o.final_run);
    std::vector<qb::RowMaker> makers;
    std::vector<std::vector<qb::FlowRow>> rows;
    const auto maker = [&](std::size_t i) -> qb::RowMaker& {
        while (makers.size() <= i) makers.emplace_back(o.every), rows.emplace_back();
        return makers[i];
    };
    const auto stocks = qb::walk_day(
        day.data(), day.size(), o.symbols,
        [&](const qb::StockBook& s, const qb::Trade& t) { maker(s.index).trade(t); },
        [&](const qb::StockBook& s, const qb::Event& e) {
            if (e.ts >= o.to || !s.book.trading()) return;
            maker(s.index).update(e.ts, qb::read_depth(s.book.book()), [&](const qb::FlowRow& r) {
                if (r.ts >= o.from) rows[s.index].push_back(r);
            });
        });
    std::filesystem::create_directories(o.out);
    for (const auto& s : stocks) {
        maker(s->index);
        write_rows(std::filesystem::path(o.out) / (s->symbol + ".qbs"), rows[s->index]);
        std::printf("%s %zu rows\n", s->symbol.c_str(), rows[s->index].size());
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        run(read_options(argc, argv));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qb_dataset: %s\n", e.what());
        return 1;
    }
}
