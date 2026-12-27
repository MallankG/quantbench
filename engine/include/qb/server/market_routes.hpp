#pragma once
// /book: the order book at one moment. /candles: prices per time bucket.
#include "qb/ingest/book_builder.hpp"
#include "qb/server/api.hpp"

namespace qb::server {

// Plays the day's events up to (not including) `time` and shows what stands in
// the book. No snapshots are stored: a full day of one stock takes well under a second.
inline json book_at(const Service& s, const std::string& day, const std::string& symbol,
                    std::uint64_t time, std::uint64_t levels) {
    const Table& events = s.db.table(day, symbol, "events");
    // There can never be more orders than events, and the writer had a limit too.
    BookBuilder book(static_cast<std::uint32_t>(
        std::min<std::uint64_t>(events.rows() + 1, WriterOptions{}.max_orders)));
    std::uint64_t last = 0;
    json trade;
    for (TableCursor c(events); !c.done(); c.next()) {
        const Event e = event_at(c.columns(), c.row());
        if (e.ts >= time) break;
        last = e.ts;
        book.apply(
            e, [](const Quote&) {},
            [&](const Trade& t) {
                trade = {{"price", static_cast<double>(t.price) / 10'000},
                         {"qty", t.qty},
                         {"time", query::time_text(as_i64(t.ts))}};
            });
    }
    const auto side = [&](Side which) {
        json out = json::array();
        if (!book.book()) return out;
        book.book()->side(which).for_each([&](std::int32_t key, const le::Level& level) {
            if (out.size() == levels) return false;
            int orders = 0;
            for (le::OrderIdx i = level.head; i != le::kNil; i = book.market().pool()[i].next)
                ++orders;
            out.push_back(
                {static_cast<double>(le::key_to_price(which, key)) / 10'000, level.qty, orders});
            return true;
        });
        return out;
    };
    return {{"ts", query::time_text(as_i64(last))},
            {"bids", side(Side::Buy)},
            {"asks", side(Side::Sell)},
            {"trading", book.trading()},
            {"last_trade", trade}};
}

// Open, high, low, close and volume. A bucket without a trade is left out.
inline json candles(const Service& s, const std::string& day, const std::string& symbol,
                    const std::string& bucket) {
    query::Limits limits;
    limits.rows = 5'000;
    const query::Plan plan = query::parse_plan(json{{"table", "trades"},
                                                    {"day", day},
                                                    {"symbol", symbol},
                                                    {"group_by", {"bucket:" + bucket}},
                                                    {"limit", limits.rows},
                                                    {"select",
                                                     {{{"fn", "first"}, {"col", "price"}},
                                                      {{"fn", "max"}, {"col", "price"}},
                                                      {{"fn", "min"}, {"col", "price"}},
                                                      {{"fn", "last"}, {"col", "price"}},
                                                      {{"fn", "sum"}, {"col", "qty"}}}}},
                                               s.catalog, limits);
    const query::Result r = s.run(plan);
    if (r.rows.size() == limits.rows)
        throw ApiError(400, "too_many", "Too many candles. Use a wider bucket.");
    json out = json::array();
    for (const auto& row : r.rows) {
        const auto price = [&](std::size_t i) {  // null when no trade had one
            const auto* p = std::get_if<double>(&row[i]);
            return p ? json(*p) : json();
        };
        out.push_back({{"t", query::time_text(std::get<std::int64_t>(row[0]))},
                       {"o", price(1)},
                       {"h", price(2)},
                       {"l", price(3)},
                       {"c", price(4)},
                       {"v", std::get<std::int64_t>(row[5])}});
    }
    return out;
}

inline void add_market_routes(Api& api) {
    const Service& s = api.service;
    api.get("/api/book", [&s](const Params& p) {
        const auto [day, symbol] = p.day_and_symbol();
        const std::uint64_t time = p.time("time"), levels = p.number("levels", 10, 1, 50);
        // Playing a day needs some 25 MB of its own, so visitors take turns.
        static std::mutex one_at_a_time;
        const std::lock_guard turn(one_at_a_time);
        return book_at(s, day, symbol, time, levels);
    });
    api.get("/api/candles", [&s](const Params& p) {
        const auto [day, symbol] = p.day_and_symbol();
        return candles(s, day, symbol, p.text("bucket", "1m"));
    });
}

}  // namespace qb::server
