// Whole days: what goes in must come out, and nothing half-written is ever seen.
#include <gtest/gtest.h>

#include <map>

#include "le/demo/replay.hpp"
#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/database.hpp"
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
}  // namespace
