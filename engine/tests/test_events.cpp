// ITCH bytes to Events, and Events back to the same book.
#include <gtest/gtest.h>

#include "le/demo/replay.hpp"
#include "qb/ingest/book_builder.hpp"
#include "qb/ingest/itch_reader.hpp"

namespace {
using namespace qb;

TEST(Time, ParseAndFormat) {
    std::uint64_t ns = 0;
    EXPECT_TRUE(parse_time("09:30", ns));
    EXPECT_EQ(ns, 34'200 * kNanos);
    EXPECT_TRUE(parse_time("9:30:01.5", ns));
    EXPECT_EQ(ns, 34'201 * kNanos + 500'000'000);
    EXPECT_EQ(format_time(ns), "09:30:01");
    EXPECT_EQ(format_time(ns, true), "09:30:01.500000000");
    EXPECT_TRUE(parse_time("24:00", ns));
    for (const char* bad : {"", "9", "9:", ":30", "25:00", "09:60", "09:30:60", "9:30x", "9:30:",
                            "9:30.5", "1:2:3:4", "24:01", "09:30:00.1234567891"})
        EXPECT_FALSE(parse_time(bad, ns)) << bad;
}

// A file can say anything, also a side that does not exist.
TEST(Events, AnUnknownSideIsNoCrash) {
    BookBuilder book(16);
    Event e;
    e.order_id = 1, e.qty = 100, e.price = 10'000, e.side = 200;
    book.apply(e);
    EXPECT_EQ(book.bbo().ask, 10'000);  // everything but 0 sells
}

// The book from Events must equal LatencyEngine's own, after every message.
TEST(Events, SameBookAsTheRawFile) {
    const auto day = le::demo::make_day(7, 5);
    le::MarketBook raw(1U << 16);
    const le::SymbolId loc = 2;
    BookBuilder mine(1U << 16);
    std::uint64_t events = 0, quotes = 0, trades = 0;
    ItchDecoder decoder(
        [&](le::SymbolId s, const Event& e) {
            if (s != loc) return;
            ++events;
            mine.apply(e, [&](const Quote& q) {
                ++quotes;
                EXPECT_EQ(q.seq, e.seq);
            }, [&](const Trade& t) {
                ++trades;
                EXPECT_GT(t.price, 0);
            });
        },
        [&](le::SymbolId s, const std::string& name) {
            EXPECT_EQ(s == loc, name == "BOLT");
        });
    for (std::size_t at = 0; at + 2 <= day.size();) {
        const std::size_t len = le::itch::load_be<std::uint16_t>(&day[at]);
        raw.apply(&day[at + 2], len);
        decoder.message(&day[at + 2], len);
        ASSERT_EQ(raw.bbo(loc), mine.bbo());
        ASSERT_EQ(raw.trading(loc), mine.trading());
        at += 2 + len;
    }
    EXPECT_TRUE(mine.clean());
    EXPECT_EQ(decoder.counts().bad, 0U);
    EXPECT_GT(events, 1000U);
    EXPECT_GT(quotes, 100U);
    EXPECT_GT(trades, 100U);
}
TEST(Events, EverySeqIsItsPlaceInTheFile) {
    const auto day = le::demo::make_day(7, 1);
    std::uint64_t last = 0, n = 0;
    ItchDecoder d([&](le::SymbolId, const Event& e) {
        EXPECT_TRUE(n++ == 0 || e.seq > last);
        last = e.seq;
    }, [](le::SymbolId, const std::string&) {});
    EXPECT_EQ(d.buffer(day.data(), day.size()), day.size());
    EXPECT_LT(last, d.counts().messages);
    EXPECT_EQ(d.counts().events, n);
}
}  // namespace
