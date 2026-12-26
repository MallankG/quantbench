// Order flow bars of one day as a table, for python/qb_models/order_flow.py.
//   qb_flow DAY.itch|demo:SEED:MINUTES [--from=10:00] [--to=15:30] [--seconds=10] [--final]
#include <cstdio>
#include <cstring>

#include "qb/flow/day_books.hpp"
#include "qb/flow/day_source.hpp"
#include "qb/flow/order_flow.hpp"

namespace {

struct Options {
    std::string day;
    std::uint64_t from = 10 * 3600 * qb::kNanos, to = (15 * 3600 + 30 * 60) * qb::kNanos;
    std::uint64_t seconds = 10;
    bool final_run = false;
};

Options read_options(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        bool ok = true;
        if (a.rfind("--from=", 0) == 0) ok = qb::parse_time(a.substr(7), o.from);
        else if (a.rfind("--to=", 0) == 0) ok = qb::parse_time(a.substr(5), o.to);
        else if (a.rfind("--seconds=", 0) == 0) o.seconds = std::stoull(a.substr(10));
        else if (a == "--final") o.final_run = true;
        else if (a[0] != '-' && o.day.empty()) o.day = a;
        else ok = false;
        if (!ok) throw std::invalid_argument("cannot use " + a);
    }
    if (o.day.empty()) throw std::invalid_argument("name a day");
    return o;
}

void run(const Options& o) {
    const qb::DaySource day(o.day, o.final_run);
    std::vector<qb::BarMaker> bars;
    std::printf("symbol,start,mid2_open,mid2_close,updates,depth_sum,still");
    for (std::size_t m = 1; m <= qb::kFlowLevels; ++m) std::printf(",flow%zu", m);
    std::printf("\n");
    const auto print = [](const std::string& symbol, const qb::FlowBar& b) {
        std::printf("%s,%llu,%lld,%lld,%llu,%llu,%lld", symbol.c_str(),
                    static_cast<unsigned long long>(b.start / qb::kNanos),
                    static_cast<long long>(b.mid2_open), static_cast<long long>(b.mid2_close),
                    static_cast<unsigned long long>(b.updates),
                    static_cast<unsigned long long>(b.depth_sum), static_cast<long long>(b.still));
        for (const std::int64_t f : b.flow) std::printf(",%lld", static_cast<long long>(f));
        std::printf("\n");
    };
    const auto stocks = qb::walk_day(
        day.data(), day.size(), {}, [](const qb::StockBook&, const qb::Trade&) {},
        [&](const qb::StockBook& s, const qb::Event& e) {
            while (bars.size() <= s.index) bars.emplace_back(o.from, o.to, o.seconds * qb::kNanos);
            bars[s.index].update(e.ts, qb::read_depth(s.book.book()), s.book.trading(),
                                 [&](const qb::FlowBar& b) { print(s.symbol, b); });
        });
    for (const auto& s : stocks)
        if (s->index < bars.size())
            bars[s->index].advance(o.to, [&](const qb::FlowBar& b) { print(s->symbol, b); });
}

}  // namespace

int main(int argc, char** argv) {
    try {
        run(read_options(argc, argv));
    } catch (const std::exception& e) {
        std::fprintf(stderr, "qb_flow: %s\n", e.what());
        return 1;
    }
}
