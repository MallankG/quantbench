// Whole days: what goes in must come out, and nothing half-written is ever seen.
#include <gtest/gtest.h>
#include <signal.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/user.h>
#include <sys/wait.h>

#include <fstream>
#include <map>
#include <random>
#include <thread>

#include "le/demo/replay.hpp"
#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/verify.hpp"
#include "tickdb_util.hpp"

namespace {
using namespace qb;
using qb::test::TempDir;

struct Day {  // everything a day should hold, worked out without the database
    std::map<std::string, std::vector<Event>> events;
    std::map<std::string, std::vector<Quote>> quotes;
    std::map<std::string, std::vector<Trade>> trades;
};
Day read_day(const std::vector<std::uint8_t>& bytes) {
    Day day;
    std::map<le::SymbolId, std::string> names{{0, std::string(kMarketSymbol)}};
    std::map<std::string, BookBuilder> books;
    ItchDecoder d(
        [&](le::SymbolId s, const Event& e) {
            const std::string& name = names.at(s);
            day.events[name].push_back(e);
            if (s != 0)
                books.try_emplace(name, 1U << 16).first->second.apply(
                    e, [&](const Quote& q) { day.quotes[name].push_back(q); },
                    [&](const Trade& t) { day.trades[name].push_back(t); });
        },
        [&](le::SymbolId s, const std::string& name) { names[s] = name; });
    d.buffer(bytes.data(), bytes.size());
    return day;
}
DayReport write_day(const std::string& root, const std::string& name, const Day& day) {
    DayWriter w(root, name, {.max_orders = 1U << 16});
    for (const auto& [symbol, events] : day.events)
        for (const Event& e : events) w.append(symbol, e);
    return w.finish();
}
template <class Row, class At>
std::vector<Row> read_all(const Table& t, At&& at) {
    std::vector<Row> out;
    for (TableCursor c(t); !c.done(); c.next()) out.push_back(at(c.columns(), c.row()));
    return out;
}

TEST(TickDb, ADayComesBackExactly) {
    TempDir dir;
    const Day day = read_day(le::demo::make_day(11, 30));
    const DayReport report = write_day(dir.path(), "2025-01-02", day);
    EXPECT_TRUE(report.clean);
    EXPECT_EQ(report.symbols, 3U);

    const Database db(dir.path());
    EXPECT_EQ(db.days(), std::vector<std::string>{"2025-01-02"});
    EXPECT_EQ(db.symbols("2025-01-02"), (std::vector<std::string>{"ACME", "BOLT", "CRUX"}));
    std::uint64_t events = 0, blocks = 0;
    for (const auto& [symbol, want] : day.events) {
        std::vector<Event> got;
        db.scan_events("2025-01-02", symbol, [&](const Event& e) { got.push_back(e); });
        EXPECT_EQ(got, want) << symbol;
        events += got.size();
        blocks += db.table("2025-01-02", symbol, "events").blocks();
        if (symbol == kMarketSymbol) continue;
        EXPECT_EQ(read_all<Quote>(db.table("2025-01-02", symbol, "quotes"), quote_at),
                  day.quotes.at(symbol));
        EXPECT_EQ(read_all<Trade>(db.table("2025-01-02", symbol, "trades"), trade_at),
                  day.trades.at(symbol));
    }
    EXPECT_EQ(events, report.events);
    EXPECT_GT(blocks, day.events.size()) << "the day is too small to test more than one block";
    EXPECT_EQ(db.table("2025-01-02", kMarketSymbol, "quotes").rows(), 0U);
}

// The proof that qb_ingest --verify runs must pass on a true copy, and notice
// the smallest lie.
TEST(TickDb, VerifyAcceptsTheDayAndNoOther) {
    const auto bytes = le::demo::make_day(13, 2);
    const Day day = read_day(bytes);
    const auto verify = [&](const Day& stored, std::uint64_t full_every = 64) {
        TempDir dir;
        write_day(dir.path(), "2025-01-02", stored);
        const Database db(dir.path());
        return DayVerifier(db, "2025-01-02", 1U << 16, full_every)
            .run(bytes.data(), bytes.size());
    };
    const VerifyReport r = verify(day), all = verify(day, 1);
    std::uint64_t events = 0;
    for (const auto& [symbol, list] : day.events) events += list.size();
    EXPECT_EQ(r.events, events);
    EXPECT_EQ(all.sides_compared, all.changes_compared);
    EXPECT_EQ(r.changes_compared, all.changes_compared);
    EXPECT_EQ(r.sides_compared, r.changes_compared / 64);
    EXPECT_GT(all.levels_compared, all.sides_compared);

    const auto lie = [&](auto&& change) {
        Day wrong = day;
        change(wrong.events.at("BOLT"));
        EXPECT_THROW(verify(wrong), std::runtime_error);
    };
    lie([](std::vector<Event>& e) { e[e.size() / 2].qty += 1; });
    lie([](std::vector<Event>& e) { e[e.size() / 2].ts += 1; });
    lie([](std::vector<Event>& e) { e.pop_back(); });
    lie([](std::vector<Event>& e) { e.erase(e.begin()); });
    lie([](std::vector<Event>& e) {
        Event extra = e.back();
        extra.seq += 1'000'000;
        e.push_back(extra);
    });
}

TEST(TickDb, SharesAtAPrice) {
    le::OrderPool pool(1000);
    for (const Price tick : {100, 1}) {  // the ladder has a coarse and a fine grid
        le::SideLadder side;
        std::map<std::int32_t, std::uint64_t> want;
        std::mt19937_64 rng(14);
        for (int i = 0; i < 300; ++i) {
            const auto key = static_cast<std::int32_t>(500'000 + tick * static_cast<int>(rng() % 9'000));
            const le::OrderIdx o = pool.allocate();
            pool[o] = {1, le::kNil, le::kNil, key, 10, 0, 1, Side::Buy, false};
            side.append(pool, o, key);
            want[key] += 10;
        }
        for (std::int32_t key = 499'000; key < 500'000 + tick * 9'100; key += tick) {
            const auto it = want.find(key);
            ASSERT_EQ(shares_at(side, key), it == want.end() ? 0 : it->second) << key;
        }
    }
}

TEST(TickDb, StatsCoverEveryBlock) {
    TempDir dir;
    const Day day = read_day(le::demo::make_day(12, 30));
    write_day(dir.path(), "2025-01-02", day);
    const Database db(dir.path());
    const Table& t = db.table("2025-01-02", "ACME", "events");
    std::vector<std::int64_t> v(kBlockRows + kDecodeSlack);
    std::uint64_t rows = 0;
    for (std::size_t b = 0; b < t.blocks(); ++b)
        for (int c = 0; c < static_cast<int>(t.columns().size()); ++c) {
            const std::uint32_t n = t.decode(c, b, v.data());
            const BlockStats s = t.stats(c, b);
            EXPECT_EQ(s.rows, n);
            EXPECT_EQ(s.min, *std::min_element(v.begin(), v.begin() + n));
            EXPECT_EQ(s.max, *std::max_element(v.begin(), v.begin() + n));
            if (c == 0) rows += n;
        }
    EXPECT_EQ(rows, t.rows());
}

TEST(TickDb, AskingForWhatIsNotThere) {
    TempDir dir;
    write_day(dir.path(), "2025-01-02", read_day(le::demo::make_day(1, 1)));
    const Database db(dir.path());
    EXPECT_THROW((void)db.symbols("2025-01-03"), std::invalid_argument);
    EXPECT_THROW((void)db.table("2025-01-02", "AAPL", "events"), std::invalid_argument);
    EXPECT_THROW((void)db.table("2025-01-02", "ACME", "orders"), std::invalid_argument);
    const Table& t = db.table("2025-01-02", "ACME", "events");
    EXPECT_EQ(t.column("price"), 5);
    EXPECT_EQ(t.column("nope"), -1);
    std::vector<std::int64_t> v(kBlockRows + kDecodeSlack);
    EXPECT_THROW(t.decode(0, t.blocks(), v.data()), std::out_of_range);
    EXPECT_THROW(t.decode(-1, 0, v.data()), std::out_of_range);
    EXPECT_THROW(Database(dir.path() + "/nowhere"), std::runtime_error);
}

TEST(TickDb, WriterRefusesBadInput) {
    TempDir dir;
    EXPECT_THROW(DayWriter(dir.path(), "8 December"), std::invalid_argument);
    DayWriter w(dir.path(), "2025-01-02", {.max_orders = 1024});
    EXPECT_THROW(DayWriter(dir.path(), "2025-01-02"), std::runtime_error) << "two writers";
    Event e;
    e.type = EventType::Hidden, e.seq = 5;
    for (const char* bad : {"", "..", ".hidden", "a/b", "TOO-LONG-FOR-A-TICKER", "A B"})
        EXPECT_THROW(w.append(bad, e), std::invalid_argument) << bad;
    w.append("ACME", e);
    EXPECT_THROW(w.append("ACME", e), std::invalid_argument) << "same seq twice";
}

TEST(TickDb, NothingIsVisibleBeforeFinish) {
    TempDir dir;
    const Day day = read_day(le::demo::make_day(3, 1));
    {
        DayWriter w(dir.path(), "2025-01-02", {.max_orders = 1U << 16});
        for (const Event& e : day.events.at("ACME")) w.append("ACME", e);
        EXPECT_TRUE(Database(dir.path()).days().empty());
    }  // never finished
    EXPECT_TRUE(Database(dir.path()).days().empty());
    EXPECT_FALSE(std::filesystem::exists(dir.path() + "/.2025-01-02.tmp"));
}

TEST(TickDb, WritingADayAgainReplacesIt) {
    TempDir dir;
    const Day old_day = read_day(le::demo::make_day(4, 1)), new_day = read_day(le::demo::make_day(5, 2));
    write_day(dir.path(), "2025-01-02", old_day);
    const Database before(dir.path());
    write_day(dir.path(), "2025-01-02", new_day);
    const Database after(dir.path());
    const auto rows = [](const Database& db) {
        return db.table("2025-01-02", "BOLT", "events").rows();
    };
    EXPECT_EQ(rows(before), old_day.events.at("BOLT").size()) << "open readers keep the old day";
    EXPECT_EQ(rows(after), new_day.events.at("BOLT").size());
    std::uint64_t n = 0;
    before.scan_events("2025-01-02", "BOLT", [&](const Event& e) {
        ASSERT_EQ(e, old_day.events.at("BOLT")[n++]);
    });
}

// Runs `body` in a child process and kills it after `stops` entries to or exits
// from the calls that change the disk (0: never). Returns how many there were,
// and at which of them the day got its name. Counting these calls instead of
// time hits the same moments on every machine and in every kind of build.
struct Stops {
    int all = 0, at_rename = 0;
};
template <class F>
Stops run_and_kill(int stops, F&& body) {
    const pid_t child = fork();
    if (child == 0) {
        ptrace(PTRACE_TRACEME, 0, nullptr, nullptr);
        raise(SIGSTOP);
        body();
        _exit(0);
    }
    int status = 0;
    waitpid(child, &status, 0);
    Stops seen;
    for (;;) {
        ptrace(PTRACE_SYSCALL, child, nullptr, nullptr);
        waitpid(child, &status, 0);
        if (WIFEXITED(status) || WIFSIGNALED(status)) return seen;
        user_regs_struct registers{};
        ptrace(PTRACE_GETREGS, child, nullptr, &registers);
        const auto call = static_cast<long>(registers.orig_rax);
        if (call != SYS_write && call != SYS_fsync && call != SYS_mkdir && call != SYS_unlinkat &&
            call != SYS_renameat2)
            continue;
        ++seen.all;
        if (call == SYS_renameat2 && seen.at_rename == 0) seen.at_rename = seen.all;
        if (seen.all != stops) continue;
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
        return seen;
    }
}
// Whatever the moment a writer dies, a reader finds the complete old day or the
// complete new one.
TEST(TickDb, KilledWriterLeavesTheOldOrTheNewDay) {
    TempDir dir;
    const Day old_day = read_day(le::demo::make_day(6, 1)), new_day = read_day(le::demo::make_day(7, 1));
    const auto holds = [&](const Day& want) {
        const Database db(dir.path());
        for (const auto& [symbol, events] : want.events) {
            std::vector<Event> got;
            db.scan_events("2025-01-02", symbol, [&](const Event& e) { got.push_back(e); });
            if (got != events) return false;
        }
        return true;
    };
    const auto write_new = [&] { write_day(dir.path(), "2025-01-02", new_day); };
    write_day(dir.path(), "2025-01-02", old_day);
    const Stops full = run_and_kill(0, write_new);
    ASSERT_TRUE(holds(new_day));
    ASSERT_GT(full.at_rename, 20);
    // 16 moments spread over the run, and every one around the rename.
    std::vector<int> moments;
    for (int i = 0; i < 16; ++i) moments.push_back(1 + full.all * i / 16);
    for (int i = -20; i < 20; ++i) moments.push_back(full.at_rename + i);
    int saw_old = 0, saw_new = 0;
    for (const int stop : moments) {
        write_day(dir.path(), "2025-01-02", old_day);
        run_and_kill(stop, write_new);
        const bool is_old = holds(old_day), is_new = holds(new_day);
        ASSERT_NE(is_old, is_new) << "killed at " << stop << " of " << full.all;
        saw_old += is_old, saw_new += is_new;
    }
    EXPECT_GE(saw_old, 20);
    EXPECT_GE(saw_new, 19);
    // The next writer cleans up what the dead ones left.
    write_new();
    EXPECT_FALSE(std::filesystem::exists(dir.path() + "/.2025-01-02.tmp"));
}

// Readers open the database again and again while a writer replaces the day.
TEST(TickDb, ReadersNeverSeeAMixWhileADayIsReplaced) {
    TempDir dir;
    const Day a = read_day(le::demo::make_day(8, 1)), b = read_day(le::demo::make_day(9, 1));
    write_day(dir.path(), "2025-01-02", a);
    std::atomic<bool> stop{false};
    std::thread writer([&] {
        for (int i = 0; i < 20; ++i) write_day(dir.path(), "2025-01-02", i % 2 ? a : b);
        stop = true;
    });
    int opened = 0;
    while (!stop) {
        const Database db(dir.path());
        std::vector<std::uint64_t> got, want_a, want_b;
        for (const char* symbol : {"ACME", "BOLT", "CRUX"}) {
            got.push_back(db.table("2025-01-02", symbol, "events").rows());
            got.push_back(db.table("2025-01-02", symbol, "quotes").rows());
            want_a.push_back(a.events.at(symbol).size()), want_a.push_back(a.quotes.at(symbol).size());
            want_b.push_back(b.events.at(symbol).size()), want_b.push_back(b.quotes.at(symbol).size());
        }
        EXPECT_TRUE(got == want_a || got == want_b);
        ++opened;
    }
    writer.join();
    EXPECT_GT(opened, 0);
}

// A day folder that cannot be read is an error. Only one that was replaced is
// worth another look.
TEST(TickDb, AFolderThatCannotBeReadIsAnErrorAndNotAnEndlessLoop) {
    TempDir dir;
    write_day(dir.path(), "2025-01-02", read_day(le::demo::make_day(1, 1)));
    using std::filesystem::perms;
    std::filesystem::permissions(dir.path(), perms{0755});
    std::filesystem::permissions(dir.path() + "/2025-01-02", perms::none);
    const pid_t child = fork();
    if (child == 0) {
        alarm(10);
        if (geteuid() == 0 && setuid(65'534) != 0) _exit(2);  // root may read everything
        try {
            const Database db(dir.path());
        } catch (const std::exception&) {
            _exit(0);
        }
        _exit(1);
    }
    int status = 0;
    waitpid(child, &status, 0);
    EXPECT_TRUE(WIFEXITED(status)) << "killed by signal " << WTERMSIG(status);
    EXPECT_EQ(WEXITSTATUS(status), 0);
    std::filesystem::permissions(dir.path() + "/2025-01-02", perms{0755});
}

TEST(TickDb, ManyThreadsReadOneTable) {
    TempDir dir;
    const Day day = read_day(le::demo::make_day(10, 5));
    write_day(dir.path(), "2025-01-02", day);
    const Database db(dir.path());
    std::vector<std::thread> threads;
    std::atomic<int> right{0};
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&] {
            std::vector<Event> got;
            db.scan_events("2025-01-02", "ACME", [&](const Event& e) { got.push_back(e); });
            right += got == day.events.at("ACME");
        });
    for (auto& t : threads) t.join();
    EXPECT_EQ(right, 4);
}

// One wrong byte anywhere in a file: the reader must notice, and other tables
// must stay readable.
TEST(TickDb, OneWrongByteIsNoticed) {
    TempDir dir;
    const Day day = read_day(le::demo::make_day(11, 1));
    write_day(dir.path(), "2025-01-02", day);
    const std::string path = dir.path() + "/2025-01-02/ACME/events.qbt";
    const auto size = std::filesystem::file_size(path);
    const auto flip = [&](std::uint64_t at) {
        std::fstream f(path, std::ios::in | std::ios::out | std::ios::binary);
        f.seekg(static_cast<std::streamoff>(at));
        const int c = f.get();
        f.seekp(static_cast<std::streamoff>(at));
        f.put(static_cast<char>(c ^ 0x10));
    };
    // From byte 8 on: the first 8 are a label for people and are not checked.
    for (std::uint64_t at = 8; at < size; at += 1 + size / 97) {
        flip(at);
        const Database db(dir.path());
        EXPECT_THROW(db.scan_events("2025-01-02", "ACME", [](const Event&) {}), std::runtime_error)
            << "byte " << at;
        EXPECT_GT(db.table("2025-01-02", "ACME", "quotes").rows(), 0U);
        flip(at);
    }
    Database(dir.path()).scan_events("2025-01-02", "ACME", [](const Event&) {});
    for (const std::uint64_t cut : {std::uint64_t{0}, std::uint64_t{10}, size / 2, size - 1}) {
        std::filesystem::resize_file(path, cut);
        EXPECT_THROW((void)Database(dir.path()).table("2025-01-02", "ACME", "events"),
                     std::runtime_error);
    }
}
}  // namespace
