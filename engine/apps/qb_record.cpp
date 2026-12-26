// Records LatencyEngine's live feed, and turns the log into a database day.
//
//   qb_record record  --log=DIR                 listen until the exchange closes, or Ctrl-C
//   qb_record check   --log=DIR/SESSION         read the log; with --journal=FILE compare it
//                                               with the exchange's own record of the day
//   qb_record end-day --log=DIR/SESSION --db=DIR --day=2025-12-26 [--delete-log=1]
#include <charconv>
#include <csignal>
#include <cstdio>
#include <map>

#include "le/exchange/itch_encode.hpp"
#include "le/exchange/journal.hpp"
#include "le/match/matching_engine.hpp"
#include "qb/recorder/end_of_day.hpp"
#include "qb/recorder/recorder.hpp"

namespace {
using qb::RecorderOutcome;
using ull = unsigned long long;

std::atomic<bool> g_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free);  // so a signal handler may write it

struct Option {
    std::string value;
    const char* help;
};
std::map<std::string, Option> g_options{
    {"feed-a", {"239.192.0.1:31001", "market data feed A"}},
    {"feed-b", {"239.192.0.2:31002", "market data feed B"}},
    {"retransmit", {"127.0.0.1:31003", "the exchange's address for lost messages"}},
    {"snapshot", {"127.0.0.1:31004", "snapshot service, for what the exchange forgot; empty = none"}},
    {"interface", {"127.0.0.1", "local IP of the multicast network card"}},
    {"log", {"", "folder for logs (record), or one log in it (check, end-day)"}},
    {"segment-mb", {"256", "start a new file after this many MB"}},
    {"sync-ms", {"10", "flush to disk at least this often. A crash loses at most this much"}},
    {"sync-messages", {"100000", "... or after this many messages"}},
    {"status-ms", {"1000", "how often to print the last logged message (0 = never)"}},
    {"journal", {"", "check: a journal written by le_exchange"}},
    {"db", {"", "end-day: folder of the tick database"}},
    {"day", {"", "end-day: the day's name, such as 2025-12-26"}},
    {"delete-log", {"0", "end-day: 1 = delete the log once the database is proven to hold it all"}},
};
const std::string& text(const char* name) { return g_options.at(name).value; }
std::uint64_t number(const char* name) {
    const std::string& s = text(name);
    std::uint64_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size() || v > 1'000'000'000)
        throw std::invalid_argument("bad number for --" + std::string(name) + ": " + s);
    return v;
}
const std::string& needed(const char* name) {
    if (text(name).empty()) throw std::invalid_argument("--" + std::string(name) + " is required");
    return text(name);
}
int usage() {
    std::printf("usage: qb_record record|check|end-day [--option=value ...]   (defaults shown)\n");
    for (const auto& [name, o] : g_options)
        std::printf("  --%s=%s\n        %s\n", name.c_str(), o.value.c_str(), o.help);
    return 2;
}

void print_run(const qb::Recorder<>& r) {
    const auto& s = r.stats();
    if (r.log() == nullptr) return;
    const auto& cut = r.log()->recovery();
    if (cut.cut_files != 0)
        std::printf("the log had a damaged end: %llu bytes cut off and kept in a .cut file\n",
                    ull(cut.cut_bytes));
    std::printf("log %s: went on at message %llu, now holds all up to %llu\n", r.folder().c_str(),
                ull(r.resumed_at()), ull(r.durable() - 1));
    std::printf("packets %llu (broken %llu), %llu requests for lost messages, %llu flushes\n",
                ull(s.packets), ull(s.malformed), ull(s.requests), ull(r.log()->syncs()));
    std::printf("queue full %llu times, %llu messages fetched again for that; %llu snapshots\n",
                ull(s.queue_full), ull(s.dropped), ull(s.snapshots));
    le::Histogram::print_header();
    r.packet_to_queue().print_row("packet read -> all in the queue", le::ns_per_tick());
}

int record() {
    qb::RecorderConfig cfg;
    cfg.feed_a = le::net::parse_endpoint(text("feed-a"));
    cfg.feed_b = le::net::parse_endpoint(text("feed-b"));
    cfg.retransmit = le::net::parse_endpoint(text("retransmit"));
    if (!text("snapshot").empty()) cfg.snapshot = le::net::parse_endpoint(text("snapshot"));
    cfg.interface_ip = text("interface");
    cfg.log = needed("log");
    cfg.segment_bytes = number("segment-mb") << 20;
    cfg.sync_ns = number("sync-ms") * 1'000'000;
    cfg.sync_messages = number("sync-messages");
    const auto status_every = std::chrono::milliseconds(number("status-ms"));

    struct sigaction sa {};
    sa.sa_handler = [](int) { g_stop.store(true, std::memory_order_relaxed); };
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    signal(SIGXFSZ, SIG_IGN);  // a file size limit is a disk error like any other
    for (;;) {
        // A new object after a disk error or a new run of the exchange: it opens
        // the log and asks for the rest, exactly as after a crash.
        qb::Recorder<> r(cfg);
        std::printf("listening to %s and %s\n", text("feed-a").c_str(), text("feed-b").c_str());
        std::fflush(stdout);
        std::atomic<bool> over{false};
        std::thread status([&] {
            for (auto next = std::chrono::steady_clock::now(); status_every.count() && !over;) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                if (std::chrono::steady_clock::now() < next) continue;
                next += status_every;
                std::printf("logged up to message %llu\n", ull(r.durable() - 1));
                std::fflush(stdout);
            }
        });
        const RecorderOutcome outcome = r.run(g_stop);
        over = true;
        status.join();
        print_run(r);
        switch (outcome) {
            case RecorderOutcome::SessionOver:
                std::printf("the exchange closed, and the log is complete\n");
                return 0;
            case RecorderOutcome::Incomplete:
                std::printf("THE EXCHANGE CLOSED, but messages %llu to %llu never arrived\n",
                            ull(r.expected()), ull(r.end_at() - 1));
                return 1;
            case RecorderOutcome::DiskError:
                std::printf("DISK ERROR: %s. Trying again in a second\n", r.error().c_str());
                std::fflush(stdout);
                std::this_thread::sleep_for(std::chrono::seconds(1));
                break;
            case RecorderOutcome::NewSession: std::printf("the exchange was restarted\n"); break;
            case RecorderOutcome::Running:
            case RecorderOutcome::Stopped: return 0;
        }
    }
}

// The exchange's journal holds the orders it received, not the feed. The matching
// engine always does the same with the same orders, so we can work out from the
// journal what the feed must have been. The recorder has no part in that.
int compare_with_journal(const std::string& folder, const std::string& path) {
    std::vector<std::vector<std::uint8_t>> logged;
    std::vector<le::Stock8> names;
    (void)qb::read_log(folder, [&](const qb::wal::Record& r) {
        if (r.kind != qb::wal::Kind::Message) return;
        logged.emplace_back(r.data, r.data + r.len);
        if (r.len != 39 || r.data[0] != 'R') return;
        std::memcpy(names.emplace_back().data(), r.data + 11, 8);
    });
    const le::JournalReader journal(path);
    // The feed opens with one system message and the names of the stocks. Those
    // are not orders, so they are not in the journal.
    const std::uint64_t opening = 1 + names.size();
    if (names.size() != journal.n_symbols())
        throw std::runtime_error("the journal and the log are about different stocks");
    le::MatchingEngine engine(journal.n_symbols(), journal.max_orders());
    std::uint64_t match_no = 0, sent = opening, missing = 0, different = 0;
    for (const le::JournalRecord& rec : journal.records())
        le::replay_command(engine, rec.command, [&](const le::Event& e) {
            le::encode_event(e, names, match_no, [&](const std::uint8_t* m, std::size_t n) {
                if (sent >= logged.size()) ++missing;
                else different += !std::ranges::equal(logged[sent], std::span(m, n));
                ++sent;
            });
        });
    const std::uint64_t extra = logged.size() > sent ? logged.size() - sent : 0;
    std::printf("journal: %zu orders make %llu messages. Missing in the log %llu, different %llu, "
                "too many %llu\n", journal.records().size(), ull(sent), ull(missing),
                ull(different), ull(extra));
    return missing + different + extra == 0 ? 0 : 1;
}

int check() {
    const std::string& folder = needed("log");
    std::uint64_t messages = 0;
    const qb::LogExtent x = qb::read_log(folder, [&](const qb::wal::Record& r) {
        messages += r.kind == qb::wal::Kind::Message;
    });
    std::printf("log: %llu messages in %zu files, last one is number %llu, %s, end %s\n",
                ull(messages), x.files.size(), ull(x.at.next - 1),
                x.at.ended ? "closed by the exchange" : "still open",
                x.damaged() ? "DAMAGED (the recorder repairs that when it starts)" : "clean");
    if (x.holes != 0)
        std::printf("%llu messages are gone; %llu snapshots stand for them\n", ull(x.missing),
                    ull(x.holes));
    if (text("journal").empty()) return x.damaged() ? 1 : 0;
    if (x.holes != 0) throw std::runtime_error("a log with holes cannot be compared");
    return compare_with_journal(folder, text("journal"));
}

int end_day() {
    const std::string& folder = needed("log");
    const qb::EndOfDay r = qb::end_day(folder, needed("db"), needed("day"));
    std::printf("%s: %llu messages in the log, %llu events in the database, all compared\n",
                needed("day").c_str(), ull(r.messages), ull(r.events));
    std::printf("%zu stocks, %llu quotes, %llu trades, %.1f MB; %llu messages of kinds that the "
                "database does not keep\n", r.day.symbols, ull(r.day.quotes), ull(r.day.trades),
                static_cast<double>(r.day.bytes) / 1e6, ull(r.skipped));
    if (r.log.missing != 0) std::printf("%llu messages are gone for good\n", ull(r.log.missing));
    if (r.bad != 0) std::printf("%llu MESSAGES COULD NOT BE READ\n", ull(r.bad));
    if (!r.day.clean) std::printf("SOME EVENTS DID NOT FIT THE BOOKS, do not trust the quotes\n");
    if (number("delete-log") == 0) return 0;
    qb::delete_log(folder, text("db"), text("day"));
    std::printf("log deleted\n");
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto eq = arg.find('=');
        const auto o = arg.starts_with("--") && eq != std::string::npos
                           ? g_options.find(arg.substr(2, eq - 2))
                           : g_options.end();
        if (o == g_options.end()) {
            std::fprintf(stderr, "unknown option %s\n", arg.c_str());
            return usage();
        }
        o->second.value = arg.substr(eq + 1);
    }
    try {
        if (mode == "record") return record();
        if (mode == "check") return check();
        if (mode == "end-day") return end_day();
        return usage();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
