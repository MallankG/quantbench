#pragma once
// The rows that our own price-move models read: the book and the order flow,
// one row for every `every` changes of the book. Time moves in events, not in
// seconds, so a busy minute gets many rows and a quiet one gets few.
//
// Training (qb_dataset) and live use share this file, so they cannot disagree.
#include <cmath>

#include "qb/flow/order_flow.hpp"

namespace qb {

inline constexpr std::size_t kRowFeatures = 4 * kFlowLevels + 6;
inline constexpr std::uint32_t kRowEvery = 10;

struct FlowRow {
    std::uint64_t ts = 0;
    Price bid = 0, ask = 0;
    std::array<float, kRowFeatures> x{};
};
static_assert(sizeof(FlowRow) == 200 && std::is_trivially_copyable_v<FlowRow>);

// In the order of FlowRow::x. Prices are distances from the mid price in cents,
// so that a model does not depend on how expensive a stock is today.
inline std::array<std::string, kRowFeatures> row_feature_names() {
    std::array<std::string, kRowFeatures> names;
    for (std::size_t m = 0; m < kFlowLevels; ++m) {
        const std::string n = std::to_string(m + 1);
        names[4 * m] = "ask_distance_" + n;
        names[4 * m + 1] = "ask_size_" + n;
        names[4 * m + 2] = "bid_distance_" + n;
        names[4 * m + 3] = "bid_size_" + n;
    }
    constexpr const char* rest[] = {"mid_change",       "flow_level_1",  "flow_levels_2_5",
                                    "flow_levels_6_10", "signed_trades", "time_gap"};
    std::copy(std::begin(rest), std::end(rest), names.begin() + 4 * kFlowLevels);
    return names;
}

class RowMaker {
public:
    explicit RowMaker(std::uint32_t every = kRowEvery) : every_(every) {
        if (every == 0) throw std::invalid_argument("a row needs at least one event");
    }

    // A buyer who starts a trade counts as plus. Call it before `update`.
    void trade(const Trade& t) noexcept {
        trades_ += t.aggressor * static_cast<std::int64_t>(t.qty);
    }

    // Feed it the book after every event. Calls on_row(const FlowRow&).
    template <class OnRow>
    void update(std::uint64_t ts, const Depth& now, OnRow&& on_row) {
        if (now == last_) return;
        for (std::size_t m = 0; m < kFlowLevels; ++m)
            flow_[m == 0  ? 0
                  : m < 5 ? 1
                          : 2] += level_flow(last_.bid[m], last_.ask[m], now.bid[m], now.ask[m]);
        last_ = now;
        if (!now.two_sided() || ++count_ < every_) return;
        count_ = 0;
        const bool first = row_mid2_ == 0;
        FlowRow row;
        row.ts = ts, row.bid = now.bid[0].price, row.ask = now.ask[0].price;
        fill_book(now, row);
        float* rest = &row.x[4 * kFlowLevels];
        rest[0] = cents2(first ? 0 : now.mid2() - row_mid2_);
        rest[1] = squash(flow_[0]);
        rest[2] = squash(flow_[1]);
        rest[3] = squash(flow_[2]);
        rest[4] = squash(trades_);
        rest[5] =
            first ? 0.0F : static_cast<float>(std::log1p(static_cast<double>(ts - row_ts_) / 1e6));
        row_mid2_ = now.mid2(), row_ts_ = ts, trades_ = 0, flow_ = {};
        if (!first)
            on_row(static_cast<const FlowRow&>(row));  // the first has nothing to compare with
    }

private:
    static float cents2(std::int64_t twice) noexcept {  // twice a price to cents
        return static_cast<float>(static_cast<double>(twice) / (2.0 * le::kPennyTick));
    }
    // Shares to a number near 0 to 10 that keeps its sign. Rare huge orders
    // would otherwise drown everything else.
    static float squash(std::int64_t shares) noexcept {
        return static_cast<float>(std::asinh(static_cast<double>(shares) / 100.0));
    }
    static void fill_book(const Depth& d, FlowRow& row) noexcept {
        float ask = 0, bid = 0;
        for (std::size_t m = 0; m < kFlowLevels; ++m) {
            // A missing level sits one cent behind the one before it, and is empty.
            ask = d.ask[m].qty ? cents2(2 * std::int64_t{d.ask[m].price} - d.mid2()) : ask + 1;
            bid = d.bid[m].qty ? cents2(d.mid2() - 2 * std::int64_t{d.bid[m].price}) : bid + 1;
            row.x[4 * m] = ask;
            row.x[4 * m + 1] = squash(static_cast<std::int64_t>(d.ask[m].qty));
            row.x[4 * m + 2] = bid;
            row.x[4 * m + 3] = squash(static_cast<std::int64_t>(d.bid[m].qty));
        }
    }

    std::uint32_t every_, count_ = 0;
    Depth last_;
    std::array<std::int64_t, 3> flow_{};
    std::int64_t trades_ = 0, row_mid2_ = 0;
    std::uint64_t row_ts_ = 0;
};

}  // namespace qb
