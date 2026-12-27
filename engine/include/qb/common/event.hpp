#pragma once
// One market event, the same for every part of QuantBench: the tick database
// stores it, the backtester replays it, the recorder writes it.
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

#include "le/common/types.hpp"

namespace qb {

using le::OrderId;
using le::Price;  // 1/10000 dollar, never floating point
using le::Side;

inline constexpr std::uint64_t kNanos = 1'000'000'000;  // times are ns since midnight, New York

enum class EventType : std::uint8_t {
    Add = 1,        // a new visible order joined the back of the queue at its price
    Execute = 2,    // a resting order traded at its own price
    ExecuteAt = 3,  // ... at another price (`price`); `flag` 1 = printable
    Cancel = 4,     // a resting order got smaller by `qty` and kept its place
    Delete = 5,     // a resting order left
    Replace = 6,    // order_id left; `aux` is the new order, at the back of the queue
    Hidden = 7,     // a trade against a hidden order; the visible book does not change
    Cross = 8,      // the total of one auction; `code` O opening, C closing, H reopening
    Action = 9,     // trading state in `code`: T trading, Q quotes only, H halted, P paused
    System = 10,    // whole market, in `code`: O S Q M E C, as Nasdaq defines them
};
inline constexpr std::size_t kEventTypes = 11;
inline const char* event_name(EventType t) noexcept {
    static constexpr const char* names[kEventTypes] = {
        "?",      "add",    "execute", "execute_at", "cancel", "delete",
        "replace", "hidden", "cross",   "action",     "system"};
    const auto i = static_cast<std::size_t>(t);
    return i < kEventTypes ? names[i] : names[0];
}

struct Event {
    std::uint64_t seq = 0;  // place in the day's file, counted over all stocks; never repeats
    std::uint64_t ts = 0;
    OrderId order_id = 0;
    // Replace: the new order id. ExecuteAt, Hidden, Cross: the match number. 0 for Execute,
    // which has a match number on the wire, but LatencyEngine's parser does not pass it on.
    std::uint64_t aux = 0;
    std::uint64_t qty = 0;  // Replace: the new size. Everything else: shares in this event
    Price price = 0;        // 0 where the message has none (Execute, Cancel, Delete, Action, System)
    EventType type = EventType::Add;
    std::uint8_t side = 0;  // Add, Hidden: 0 buy, 1 sell (the resting order). Otherwise 0
    std::uint8_t flag = 0;
    char code = 0;
    bool operator==(const Event&) const = default;
};
static_assert(sizeof(Event) == 48 && std::is_trivially_copyable_v<Event>);

// The best prices after an event. Written only when something in it changed.
struct Quote {
    std::uint64_t seq = 0, ts = 0;  // of the event that caused it
    Price bid = 0, ask = 0;         // 0 = nobody on that side
    std::uint64_t bid_qty = 0, ask_qty = 0;
    bool operator==(const Quote&) const = default;
};
enum class TradeKind : std::uint8_t { Visible = 0, Hidden = 1, Cross = 2 };
struct Trade {
    std::uint64_t seq = 0, ts = 0, qty = 0;
    Price price = 0;
    std::int8_t aggressor = 0;  // +1 a buyer started it, -1 a seller, 0 not known (hidden, auction)
    TradeKind kind = TradeKind::Visible;
    char cross = 0;             // the auction type, for TradeKind::Cross
    bool operator==(const Trade&) const = default;
};

// "09:30", "09:30:15.5" or "9:30" to ns since midnight. Returns false for anything else.
inline bool parse_time(std::string_view s, std::uint64_t& ns) noexcept {
    std::uint64_t part[3] = {0, 0, 0}, frac = 0, scale = kNanos;
    int at = 0, digits = 0;
    bool in_frac = false;
    for (const char c : s) {
        if (c >= '0' && c <= '9') {
            const auto d = static_cast<std::uint64_t>(c - '0');
            if (in_frac) {
                scale /= 10;
                if (scale == 0) return false;
                frac += d * scale;
            } else {
                part[at] = part[at] * 10 + d;
                if (part[at] > 99) return false;
            }
            ++digits;
        } else if (c == ':' && at < 2 && digits > 0 && !in_frac) {
            ++at, digits = 0;
        } else if (c == '.' && at == 2 && digits > 0 && !in_frac) {
            in_frac = true, digits = 0;
        } else {
            return false;
        }
    }
    if (at == 0 || digits == 0 || part[0] > 24 || part[1] > 59 || part[2] > 59) return false;
    ns = ((part[0] * 60 + part[1]) * 60 + part[2]) * kNanos + frac;
    return ns <= 24 * 3600 * kNanos;
}
inline std::string format_time(std::uint64_t ns, bool nanos = false) {
    const auto two = [](std::uint64_t v) {
        return std::string{static_cast<char>('0' + v / 10), static_cast<char>('0' + v % 10)};
    };
    const std::uint64_t s = ns / kNanos;
    std::string out = two(s / 3600) + ":" + two(s / 60 % 60) + ":" + two(s % 60);
    if (nanos) {
        std::string f = std::to_string(ns % kNanos);
        out += "." + std::string(9 - f.size(), '0') + f;
    }
    return out;
}

}  // namespace qb
