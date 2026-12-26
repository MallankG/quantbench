// Builds the database of the public site: made-up days of three invented
// companies, traded by LatencyEngine's own matching engine. The same seed gives
// the same days.
#include <iostream>

#include "le/demo/replay.hpp"
#include "qb/ingest/itch_reader.hpp"
#include "qb/query/options.hpp"
#include "qb/tickdb/day_writer.hpp"

namespace {
using le::demo::Crowd;
using std::uint64_t;

constexpr std::array<const char*, 3> kStocks{"ACME", "BOLT", "CRUX"};
constexpr uint64_t kMs = qb::kNanos / 1000, kMinute = 60 * qb::kNanos;
constexpr uint64_t kOpen = (9 * 60 + 30) * kMinute;
constexpr uint64_t kClose = 16 * 60 * kMinute;
constexpr uint64_t kFirst = kOpen - 2 * kMinute;  // orders start to collect
constexpr uint64_t kCollect = 10 * qb::kNanos;    // the closing auction collects this long

// Like le::demo::make_day, but it starts where the day before ended, and a full
// session ends with a closing auction. A shorter one just stops, like a
// recording that somebody switched off.
class DemoDay {
public:
    DemoDay(uint64_t seed, std::array<le::Price, 3>& prices, qb::DayWriter& out)
        : prices_(prices),
          engine_(kStocks.size(), 65'536),
          rng_(seed ^ 0xC0FFEE),
          decoder_(Append{&out, &auction_}, NoNames{}) {
        for (std::size_t i = 0; i < kStocks.size(); ++i) {
            names_.push_back(le::pad_ticker(kStocks[i]));
            crowds_.emplace_back(seed + i * 977, static_cast<le::SymbolId>(i), prices[i], 500);
        }
    }

    void run(uint64_t end) {
        system('O', kFirst);
        for (std::size_t i = 0; i < names_.size(); ++i) {
            std::uint8_t m[le::itch::kMaxMessage];
            put(m, le::itch::encode_directory(m, le::locate_of(static_cast<le::SymbolId>(i)),
                                              names_[i].data(), kFirst));
        }
        all(le::CmdType::StartAuction, kFirst);
        trade(kFirst, kOpen, true);
        system('Q', kOpen);
        auction_ = 'O';
        all(le::CmdType::Uncross, kOpen);
        if (end < kClose) return trade(kOpen, end, false);
        trade(kOpen, end - kCollect, false);
        all(le::CmdType::StartAuction, end - kCollect);
        trade(end - kCollect, end, true);
        auction_ = 'C';
        all(le::CmdType::Uncross, end);
        system('M', end);
    }

private:
    struct Append {
        qb::DayWriter* out;
        const char* auction;  // LatencyEngine marks every auction 'H'; Nasdaq says which one it was
        void operator()(le::SymbolId s, const qb::Event& event) const {
            qb::Event e = event;
            if (e.type == qb::EventType::Cross) e.code = *auction;
            out->append(e.type == qb::EventType::System ? qb::kMarketSymbol
                                                        : std::string_view(kStocks[s - 1U]),
                        e);
        }
    };
    struct NoNames {
        void operator()(le::SymbolId, const std::string&) const {}
    };

    void put(const std::uint8_t* m, std::size_t n) { decoder_.message(m, n); }
    void system(char code, uint64_t ts) {
        std::uint8_t m[le::itch::kMaxMessage];
        put(m, le::itch::encode_system(m, code, ts));
    }
    void run(const le::Command& c) {
        engine_.process(c, [&](const le::Event& e) {
            le::Event seen = e;
            if (e.type == le::EventType::Trade) {
                prices_[e.symbol] = e.price;  // tomorrow starts here
                // The crowd rounds its idea of a fair price down to a cent. Left alone,
                // that half a cent makes every price sink all day.
                seen.price += le::kPennyTick / 2;
            }
            for (Crowd& k : crowds_) k.on_event(seen);
            le::encode_event(e, names_, match_,
                             [&](const std::uint8_t* m, std::size_t n) { put(m, n); });
        });
    }
    void all(le::CmdType type, uint64_t ts) {
        for (std::size_t i = 0; i < kStocks.size(); ++i) {
            le::Command c;
            c.type = type, c.owner = le::kOperator, c.symbol = static_cast<le::SymbolId>(i),
            c.ts = ts;
            run(c);
        }
    }
    void trade(uint64_t from, uint64_t to, bool auction) {
        for (uint64_t ts = from; ts < to;) {
            run(crowds_[rng_() % crowds_.size()].next(ts, auction));
            // Busy after the opening, then calmer: 4 to 12 ms between orders.
            const uint64_t mean =
                auction ? 40 * kMs : 4 * kMs + std::min((ts - kOpen) / 60'000, 8 * kMs);
            ts += 1 + rng_() % (2 * mean);
        }
    }

    std::array<le::Price, 3>& prices_;
    le::MatchingEngine engine_;
    std::mt19937_64 rng_;
    std::vector<le::Stock8> names_;
    std::vector<Crowd> crowds_;
    uint64_t match_ = 0;
    char auction_ = 'O';
    qb::ItchDecoder<Append, NoNames> decoder_;
};
}  // namespace

int main(int argc, char** argv) try {
    const qb::query::Options args(
        argc, argv, "Builds a database of made-up days for tests and the public site.",
        {{"out", {"demo-db", "folder to write; days in it are replaced"}},
         {"seed", {"7", "another seed gives another market"}},
         {"days", {"3", "how many days, from 2026-01-05 on, at most 5"}},
         {"minutes", {"30", "trading time from 09:30; 390 is a full session"}}});
    const uint64_t days = args.number("days"), minutes = args.number("minutes"),
                   seed = args.number("seed");
    if (days < 1 || days > 5 || minutes < 1 || minutes > 390)
        throw std::invalid_argument("--days must be 1 to 5 and --minutes 1 to 390");
    std::array<le::Price, 3> prices{1'874'200, 426'500, 95'800};
    uint64_t bytes = 0;
    for (uint64_t d = 0; d < days; ++d) {
        const std::string day = "2026-01-0" + std::to_string(5 + d);  // Monday to Friday
        qb::DayWriter out(args.text("out"), day);
        DemoDay(seed + d * 1'000'003, prices, out).run(kOpen + minutes * kMinute);
        const qb::DayReport r = out.finish();
        if (!r.clean) throw std::logic_error("the made-up day does not fit its own order book");
        bytes += r.bytes;
        std::cout << day << ": " << r.events << " events, " << r.quotes << " quotes, " << r.trades
                  << " trades\n";
    }
    std::cout << bytes / 1'000'000 << " MB in " << args.text("out") << '\n';
} catch (const std::exception& e) {
    std::cerr << "qb_make_demo: " << e.what() << '\n';
    return 1;
}
