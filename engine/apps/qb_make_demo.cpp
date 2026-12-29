// Builds the database of the public site: made-up days of invented companies,
// traded by LatencyEngine's own matching engine. The same seed gives the same days.
#include <iostream>
#include <span>

#include "le/demo/replay.hpp"
#include "qb/ingest/itch_reader.hpp"
#include "qb/query/options.hpp"
#include "qb/tickdb/day_writer.hpp"

namespace {
using le::demo::Crowd;
using std::uint64_t;

struct Company {
    const char* name;
    le::Price price;  // on the first morning
};
constexpr std::array<Company, 12> kCompanies{{{"ACME", 1'874'200},
                                              {"BOLT", 426'500},
                                              {"CRUX", 95'800},
                                              {"DUNE", 3'128'600},
                                              {"EMBR", 238'900},
                                              {"GUST", 671'300},
                                              {"HUSK", 142'700},
                                              {"INKY", 5'406'100},
                                              {"JOLT", 1'093'400},
                                              {"KELP", 317'200},
                                              {"LOOM", 2'255'800},
                                              {"MOTH", 184'500}}};
// Three companies share one market, with its own seed and its own engine. So the
// first three trade the same days however many others there are: the published
// answers of "Ask the tape" were checked on exactly those days.
constexpr std::size_t kTogether = 3;
constexpr uint64_t kMs = qb::kNanos / 1000, kMinute = 60 * qb::kNanos;
constexpr uint64_t kOpen = (9 * 60 + 30) * kMinute;
constexpr uint64_t kClose = 16 * 60 * kMinute;
constexpr uint64_t kFirst = kOpen - 2 * kMinute;  // orders start to collect
constexpr uint64_t kCollect = 10 * qb::kNanos;    // the closing auction collects this long

// Like le::demo::make_day, but it starts where the day before ended, and a full
// session ends with a closing auction. A shorter one just stops, like a
// recording that somebody switched off. `first_seq` is where this market's
// messages start in the file of the day.
class DemoDay {
public:
    DemoDay(uint64_t seed, std::span<Company, kTogether> stocks, uint64_t first_seq,
            qb::DayWriter& out)
        : stocks_(stocks),
          engine_(kTogether, 65'536),
          rng_(seed ^ 0xC0FFEE),
          decoder_(Append{&out, &auction_, stocks, first_seq}, NoNames{}) {
        for (std::size_t i = 0; i < kTogether; ++i) {
            names_.push_back(le::pad_ticker(stocks[i].name));
            crowds_.emplace_back(seed + i * 977, static_cast<le::SymbolId>(i), stocks[i].price,
                                 500);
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
    uint64_t messages() const { return decoder_.counts().messages; }

private:
    struct Append {
        qb::DayWriter* out;
        const char* auction;  // LatencyEngine marks every auction 'H'; Nasdaq says which one it was
        std::span<const Company, kTogether> stocks;
        uint64_t first_seq;
        void operator()(le::SymbolId s, const qb::Event& event) const {
            qb::Event e = event;
            e.seq += first_seq;
            if (e.type == qb::EventType::Cross) e.code = *auction;
            if (e.type != qb::EventType::System) out->append(stocks[s - 1U].name, e);
            else if (first_seq == 0)  // the day opens and closes once, not once per market
                out->append(qb::kMarketSymbol, e);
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
                stocks_[e.symbol].price = e.price;  // tomorrow starts here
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
        for (std::size_t i = 0; i < kTogether; ++i) {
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

    std::span<Company, kTogether> stocks_;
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
         {"minutes", {"30", "trading time from 09:30; 390 is a full session"}},
         {"stocks", {"3", "how many companies: 3, 6, 9 or 12"}}});
    const uint64_t days = args.number("days"), minutes = args.number("minutes"),
                   seed = args.number("seed"), stocks = args.number("stocks");
    if (days < 1 || days > 5 || minutes < 1 || minutes > 390)
        throw std::invalid_argument("--days must be 1 to 5 and --minutes 1 to 390");
    if (stocks < kTogether || stocks > kCompanies.size() || stocks % kTogether != 0)
        throw std::invalid_argument("--stocks must be 3, 6, 9 or 12");
    auto companies = kCompanies;  // with the prices where the next day starts
    uint64_t bytes = 0;
    for (uint64_t d = 0; d < days; ++d) {
        const std::string day = "2026-01-0" + std::to_string(5 + d);  // Monday to Friday
        qb::DayWriter out(args.text("out"), day);
        uint64_t seq = 0;
        for (std::size_t i = 0; i < stocks; i += kTogether) {
            DemoDay market(seed + d * 1'000'003 + i * 15'485'863,
                           std::span(companies).subspan(i).first<kTogether>(), seq, out);
            market.run(kOpen + minutes * kMinute);
            seq += market.messages();
        }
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
