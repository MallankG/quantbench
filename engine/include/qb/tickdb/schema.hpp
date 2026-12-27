#pragma once
// The three tables, and how a row turns into numbers and back.
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "qb/common/event.hpp"

namespace qb {

inline constexpr std::uint32_t kBlockRows = 65'536;
// decode() may write this many values past a full block, so that SIMD code
// never needs a special case for the last few.
inline constexpr std::uint32_t kDecodeSlack = 64;

// Whole-market system events have no stock, so they go under this name.
inline constexpr std::string_view kMarketSymbol = "_MARKET";

inline constexpr std::array<std::string_view, 10> kEventColumns{
    "seq", "ts", "order_id", "aux", "qty", "price", "type", "side", "flag", "code"};
inline constexpr int kIdColumn = 2, kAuxColumn = 3, kTypeColumn = 6;
inline constexpr std::array<std::string_view, 6> kQuoteColumns{
    "seq", "ts", "bid", "ask", "bid_qty", "ask_qty"};
inline constexpr std::array<std::string_view, 7> kTradeColumns{
    "seq", "ts", "qty", "price", "aggressor", "kind", "cross"};

using EventRow = std::array<std::int64_t, 10>;
using QuoteRow = std::array<std::int64_t, 6>;
using TradeRow = std::array<std::int64_t, 7>;

inline std::int64_t as_i64(std::uint64_t v) noexcept { return static_cast<std::int64_t>(v); }
inline std::uint64_t as_u64(std::int64_t v) noexcept { return static_cast<std::uint64_t>(v); }

inline EventRow to_row(const Event& e) noexcept {
    return {as_i64(e.seq), as_i64(e.ts), as_i64(e.order_id), as_i64(e.aux), as_i64(e.qty),
            e.price, static_cast<std::int64_t>(e.type), e.side, e.flag,
            static_cast<unsigned char>(e.code)};
}
inline QuoteRow to_row(const Quote& q) noexcept {
    return {as_i64(q.seq), as_i64(q.ts), q.bid, q.ask, as_i64(q.bid_qty), as_i64(q.ask_qty)};
}
inline TradeRow to_row(const Trade& t) noexcept {
    return {as_i64(t.seq), as_i64(t.ts), as_i64(t.qty), t.price, t.aggressor,
            static_cast<std::int64_t>(t.kind), static_cast<unsigned char>(t.cross)};
}

// `c`: one decoded array per column, in the order of the lists above.
inline Event event_at(const std::int64_t* const* c, std::size_t i) noexcept {
    Event e;
    e.seq = as_u64(c[0][i]), e.ts = as_u64(c[1][i]);
    e.order_id = as_u64(c[2][i]), e.aux = as_u64(c[3][i]), e.qty = as_u64(c[4][i]);
    e.price = static_cast<Price>(c[5][i]), e.type = static_cast<EventType>(c[6][i]);
    e.side = static_cast<std::uint8_t>(c[7][i]), e.flag = static_cast<std::uint8_t>(c[8][i]);
    e.code = static_cast<char>(c[9][i]);
    return e;
}
inline Quote quote_at(const std::int64_t* const* c, std::size_t i) noexcept {
    return {as_u64(c[0][i]), as_u64(c[1][i]), static_cast<Price>(c[2][i]),
            static_cast<Price>(c[3][i]), as_u64(c[4][i]), as_u64(c[5][i])};
}
inline Trade trade_at(const std::int64_t* const* c, std::size_t i) noexcept {
    return {as_u64(c[0][i]), as_u64(c[1][i]), as_u64(c[2][i]), static_cast<Price>(c[3][i]),
            static_cast<std::int8_t>(c[4][i]), static_cast<TradeKind>(c[5][i]),
            static_cast<char>(c[6][i])};
}

}  // namespace qb
