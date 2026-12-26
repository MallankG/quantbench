#pragma once
// Order flow imbalance: are people adding buyers or adding sellers?
//
// Best level: Cont, Kukanov and Stoikov, https://ar5iv.labs.arxiv.org/html/1011.6402
// Ten levels: Cont, Cucuringu and Zhang, https://arxiv.org/pdf/2112.13213v3
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>

#include "qb/ingest/book_builder.hpp"

namespace qb {

inline constexpr std::size_t kFlowLevels = 10;

struct DepthLevel {
    Price price = 0;
    std::uint64_t qty = 0;
    bool operator==(const DepthLevel&) const = default;
};

// The ten best prices on each side. A missing level has quantity 0 and the
// worst possible price, so that comparing prices needs no special case.
struct Depth {
    static constexpr Price kNoBid = 0;
    static constexpr Price kNoAsk = std::numeric_limits<Price>::max();
    std::array<DepthLevel, kFlowLevels> bid{}, ask{};

    Depth() { ask.fill({kNoAsk, 0}); }
    bool operator==(const Depth&) const = default;
    bool two_sided() const noexcept { return bid[0].qty != 0 && ask[0].qty != 0; }
    // Twice the mid price, so that it stays a whole number. 0 = no mid price.
    std::int64_t mid2() const noexcept {
        return two_sided() ? std::int64_t{bid[0].price} + ask[0].price : 0;
    }
    std::uint64_t shares() const noexcept {
        std::uint64_t sum = 0;
        for (std::size_t m = 0; m < kFlowLevels; ++m) sum += bid[m].qty + ask[m].qty;
        return sum;
    }
};

inline Depth read_depth(const le::Book* book) {
    Depth d;
    if (!book) return d;
    const auto side = [&](Side s, std::array<DepthLevel, kFlowLevels>& out) {
        std::size_t m = 0;
        book->side(s).for_each([&](std::int32_t key, const le::Level& level) {
            out[m] = {le::key_to_price(s, key), level.qty};
            return ++m < kFlowLevels;
        });
    };
    side(Side::Buy, d.bid);
    side(Side::Sell, d.ask);
    return d;
}

// What one change of the book added to the pressure at one level, in shares.
// A better bid counts all its shares, a lost bid takes away all it had, and at
// an unchanged price only the difference is left. The ask is the mirror image.
constexpr std::int64_t bid_flow(const DepthLevel& was, const DepthLevel& now) noexcept {
    return (now.price >= was.price ? static_cast<std::int64_t>(now.qty) : 0) -
           (now.price <= was.price ? static_cast<std::int64_t>(was.qty) : 0);
}
constexpr std::int64_t ask_flow(const DepthLevel& was, const DepthLevel& now) noexcept {
    return (now.price <= was.price ? static_cast<std::int64_t>(now.qty) : 0) -
           (now.price >= was.price ? static_cast<std::int64_t>(was.qty) : 0);
}
constexpr std::int64_t level_flow(const DepthLevel& bid_was, const DepthLevel& ask_was,
                                  const DepthLevel& bid_now, const DepthLevel& ask_now) noexcept {
    return bid_flow(bid_was, bid_now) - ask_flow(ask_was, ask_now);
}
// The first paper's measure, straight from two best quotes in a row.
constexpr std::int64_t quote_flow(const Quote& was, const Quote& now) noexcept {
    const auto ask = [](const Quote& q) {
        return DepthLevel{q.ask_qty ? q.ask : Depth::kNoAsk, q.ask_qty};
    };
    return level_flow({was.bid, was.bid_qty}, ask(was), {now.bid, now.bid_qty}, ask(now));
}

// All that happened in one stretch of time. Bars add up: twelve bars of ten
// seconds hold exactly what one bar of two minutes holds.
struct FlowBar {
    std::uint64_t start = 0;                       // ns since midnight
    std::int64_t mid2_open = 0, mid2_close = 0;    // twice the mid price; 0 = none
    std::uint64_t updates = 0;                     // changes within the ten levels
    std::uint64_t depth_sum = 0;                   // shares in the ten levels, summed over updates
    std::int64_t still = 0;  // best level, only updates that left both best prices alone
    std::array<std::int64_t, kFlowLevels> flow{};  // one per level
};

// Cuts [from, to) into bars of equal length. Feed it the book after every event.
class BarMaker {
public:
    BarMaker(std::uint64_t from, std::uint64_t to, std::uint64_t length)
        : to_(to), length_(length) {
        if (length == 0 || from >= to || (to - from) % length != 0)
            throw std::invalid_argument("the time range must hold a whole number of bars");
        bar_.start = from;
    }

    // `trading` false (auction, halt) means that there is no usable mid price.
    template <class OnBar>
    void update(std::uint64_t ts, const Depth& now, bool trading, OnBar&& on_bar) {
        advance(ts, on_bar);
        if (ts >= bar_.start && ts < to_ && now != last_) add(now);
        last_ = now;
        mid2_ = trading ? now.mid2() : 0;
    }
    // Close every bar that ends at or before `ts`. Call it with `to` at the end.
    template <class OnBar>
    void advance(std::uint64_t ts, OnBar&& on_bar) {
        if (!started_ && ts >= bar_.start) {
            started_ = true;
            bar_.mid2_open = mid2_;
        }
        while (bar_.start < to_ && ts >= bar_.start + length_) {
            bar_.mid2_close = mid2_;
            on_bar(static_cast<const FlowBar&>(bar_));
            const std::uint64_t next = bar_.start + length_;
            bar_ = FlowBar{};
            bar_.start = next;
            bar_.mid2_open = mid2_;
        }
    }

private:
    void add(const Depth& now) {
        ++bar_.updates;
        bar_.depth_sum += now.shares();
        for (std::size_t m = 0; m < kFlowLevels; ++m)
            bar_.flow[m] += level_flow(last_.bid[m], last_.ask[m], now.bid[m], now.ask[m]);
        if (now.bid[0].price == last_.bid[0].price && now.ask[0].price == last_.ask[0].price)
            bar_.still += level_flow(last_.bid[0], last_.ask[0], now.bid[0], now.ask[0]);
    }

    std::uint64_t to_, length_;
    FlowBar bar_;
    Depth last_;
    std::int64_t mid2_ = 0;
    bool started_ = false;
};

}  // namespace qb
