#pragma once
// The dictionary of the three tables: what each column means, its unit, and the
// traps. The plan checker, the engine and the website all read this one copy.
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <string_view>

#include "qb/common/event.hpp"

namespace qb::query {

enum class TableId : std::uint8_t { Events, Quotes, Trades };

enum class Kind : std::uint8_t {
    Number,  // an id or a counter: adding them up has no meaning
    Shares,
    Money,   // whole units of 1/scale dollar
    Time,    // ns since midnight
    Choice,  // one of a few names
    Real,    // a fraction, kept as double
    Symbol,  // which stock and which day the row came from: not stored in the table
    Day,
};
enum class Formula : std::uint8_t { None, Spread, Mid, Imbalance, Notional };

struct ChoiceName {
    std::int64_t value;
    std::string_view name;
};
struct ColumnDef {
    std::string_view name;
    Kind kind = Kind::Number;
    Formula formula = Formula::None;
    std::int64_t scale = 1;        // Money: units in one dollar
    bool zero_is_missing = false;  // a price of 0 means "there is none"
    std::span<const ChoiceName> choices{};
    std::int64_t first_code = 0;  // Choice: values are first_code .. first_code + codes - 1
    std::uint32_t codes = 0;
    std::string_view unit;
    std::string_view text;
};
struct TableDef {
    TableId id;
    std::string_view name;
    std::string_view text;
    std::span<const ColumnDef> columns;
};

// A value that is not there, such as the spread when nobody wants to buy. It
// never matches a condition and no function counts it.
inline constexpr std::int64_t kMissing = std::numeric_limits<std::int64_t>::min();

inline constexpr std::int64_t kDollar = 10'000;

// Letters that Nasdaq uses are kept as they are; 0 is "none".
inline constexpr std::uint32_t kLetters = 128;
inline constexpr ChoiceName kCodeNames[] = {{0, "none"}, {'O', "O"}, {'C', "C"}, {'H', "H"},
                                            {'I', "I"},  {'T', "T"}, {'Q', "Q"}, {'P', "P"},
                                            {'S', "S"},  {'M', "M"}, {'E', "E"}};
inline constexpr ChoiceName kCrossNames[] = {
    {0, "none"}, {'O', "O"}, {'C', "C"}, {'H', "H"}, {'I', "I"}};
inline constexpr ChoiceName kTypeNames[] = {
    {1, "add"},     {2, "execute"}, {3, "execute_at"}, {4, "cancel"}, {5, "delete"},
    {6, "replace"}, {7, "hidden"},  {8, "cross"},      {9, "action"}, {10, "system"}};
inline constexpr ChoiceName kSideNames[] = {{0, "buy"}, {1, "sell"}};
inline constexpr ChoiceName kAggressorNames[] = {{-1, "sell"}, {0, "unknown"}, {1, "buy"}};
inline constexpr ChoiceName kKindNames[] = {{0, "visible"}, {1, "hidden"}, {2, "cross"}};

inline constexpr ColumnDef kEventColumns[] = {
    {.name = "seq",
     .unit = "count",
     .text = "Place of the message in the day's file, counted over all stocks. Never repeats."},
    {.name = "ts",
     .kind = Kind::Time,
     .unit = "time",
     .text = "When it happened, New York time, to the nanosecond."},
    {.name = "order_id", .unit = "id", .text = "The exchange's number for the order."},
    {.name = "aux",
     .unit = "id",
     .text = "For replace: the new order's number. For execute_at, hidden and cross: the match "
             "number. Otherwise 0."},
    {.name = "qty",
     .kind = Kind::Shares,
     .unit = "shares",
     .text = "Shares in this event. For replace: the new size of the order."},
    {.name = "price",
     .kind = Kind::Money,
     .scale = kDollar,
     .zero_is_missing = true,
     .unit = "dollars",
     .text = "Price in the message. Missing for execute, cancel and delete, because the message "
             "has none: the trades table has the price of every trade."},
    {.name = "type",
     .kind = Kind::Choice,
     .choices = kTypeNames,
     .first_code = 0,
     .codes = 11,
     .unit = "name",
     .text = "What happened: a new order, a trade, a cancel and so on."},
    {.name = "side",
     .kind = Kind::Choice,
     .choices = kSideNames,
     .codes = 2,
     .unit = "name",
     .text = "Side of the resting order. Only add and hidden events carry it; every other type "
             "says buy, so filter on type first."},
    {.name = "flag",
     .unit = "0 or 1",
     .text = "For execute_at: 1 when the trade counts towards volume, 0 when an auction total "
             "already counts it."},
    {.name = "code",
     .kind = Kind::Choice,
     .choices = kCodeNames,
     .codes = kLetters,
     .unit = "letter",
     .text = "Letter for cross (O opening, C closing, H reopening), action (T trading, Q quotes "
             "only, H halted, P paused) and system events."},
};
inline constexpr ColumnDef kQuoteColumns[] = {
    {.name = "seq",
     .unit = "count",
     .text = "Place in the day's file of the event that changed the quote."},
    {.name = "ts",
     .kind = Kind::Time,
     .unit = "time",
     .text = "When this quote started. It lasts until the next row of the same stock."},
    {.name = "bid",
     .kind = Kind::Money,
     .scale = kDollar,
     .zero_is_missing = true,
     .unit = "dollars",
     .text = "Best buy price on Nasdaq. Missing when nobody wants to buy."},
    {.name = "ask",
     .kind = Kind::Money,
     .scale = kDollar,
     .zero_is_missing = true,
     .unit = "dollars",
     .text = "Best sell price on Nasdaq. Missing when nobody wants to sell."},
    {.name = "bid_qty",
     .kind = Kind::Shares,
     .unit = "shares",
     .text = "Shares waiting at the best buy price."},
    {.name = "ask_qty",
     .kind = Kind::Shares,
     .unit = "shares",
     .text = "Shares waiting at the best sell price."},
    {.name = "spread",
     .kind = Kind::Money,
     .formula = Formula::Spread,
     .scale = kDollar,
     .unit = "dollars",
     .text = "ask minus bid. Can be zero or negative before the open, when orders only collect. "
             "avg counts every quote once; twavg counts how long each one lasted."},
    {.name = "mid",
     .kind = Kind::Money,
     .formula = Formula::Mid,
     .scale = 2 * kDollar,
     .unit = "dollars",
     .text = "Halfway between bid and ask."},
    {.name = "imbalance",
     .kind = Kind::Real,
     .formula = Formula::Imbalance,
     .unit = "-1 to 1",
     .text = "(bid_qty - ask_qty) / (bid_qty + ask_qty). 1 means only buyers, -1 only sellers."},
};
inline constexpr ColumnDef kTradeColumns[] = {
    {.name = "seq", .unit = "count", .text = "Place in the day's file."},
    {.name = "ts", .kind = Kind::Time, .unit = "time", .text = "When it traded, New York time."},
    {.name = "qty",
     .kind = Kind::Shares,
     .unit = "shares",
     .text = "Shares traded. The sum is the volume on Nasdaq only, and it counts the auctions "
             "unless you filter on kind."},
    {.name = "price",
     .kind = Kind::Money,
     .scale = kDollar,
     .zero_is_missing = true,
     .unit = "dollars",
     .text = "Price of the trade."},
    {.name = "aggressor",
     .kind = Kind::Choice,
     .choices = kAggressorNames,
     .first_code = -1,
     .codes = 3,
     .unit = "name",
     .text = "Who started the trade. Unknown for hidden orders and auctions."},
    {.name = "kind",
     .kind = Kind::Choice,
     .choices = kKindNames,
     .codes = 3,
     .unit = "name",
     .text = "visible: hit an order that everybody could see. hidden: hit a hidden one. cross: "
             "the total of one auction, as one row."},
    {.name = "cross",
     .kind = Kind::Choice,
     .choices = kCrossNames,
     .codes = kLetters,
     .unit = "letter",
     .text = "Which auction: O opening, C closing, H reopening. Otherwise none."},
    {.name = "notional",
     .kind = Kind::Money,
     .formula = Formula::Notional,
     .scale = kDollar,
     .unit = "dollars",
     .text = "price times qty: the money that changed hands."},
};

// Known from the plan, not stored in a table.
inline constexpr ColumnDef kSymbolColumn{
    .name = "symbol", .kind = Kind::Symbol, .unit = "name", .text = "The stock."};
inline constexpr ColumnDef kDayColumn{
    .name = "day", .kind = Kind::Day, .unit = "date", .text = "The trading day."};

inline constexpr TableDef kTables[] = {
    {TableId::Events, "events",
     "Every message about a stock: orders added, traded, cut or removed.", kEventColumns},
    {TableId::Quotes, "quotes",
     "The best buy and sell price, one row for each change. A quiet minute has few rows.",
     kQuoteColumns},
    {TableId::Trades, "trades", "Every trade on Nasdaq, with each auction as one row.",
     kTradeColumns},
};
inline constexpr const TableDef& table_def(TableId id) {
    return kTables[static_cast<std::size_t>(id)];
}
inline const ColumnDef* find_column(const TableDef& t, std::string_view name) noexcept {
    for (const ColumnDef& c : t.columns)
        if (c.name == name) return &c;
    return nullptr;
}

inline std::string choice_name(const ColumnDef& c, std::int64_t value) {
    for (const ChoiceName& n : c.choices)
        if (n.value == value) return std::string(n.name);
    if (c.codes == kLetters && value > ' ' && value < 127) return {static_cast<char>(value)};
    return "?" + std::to_string(value);
}

}  // namespace qb::query
