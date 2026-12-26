#pragma once
// Our side of the market: at most one buy and one sell order, the requests on their
// way to the exchange, the risk checks and the money. The past market and the
// simulated market both use it, so a strategy behaves the same way in both.
//
// Delay: what a strategy decides after an event at time t reaches the exchange at
// t + latency. Until then the old state counts, so a cancel can lose the race
// against a fill. One number covers the whole round: feed, thinking and sending.
#include <array>
#include <optional>
#include <vector>

#include "le/trading/risk.hpp"
#include "le/trading/strategy.hpp"
#include "qb/backtest/fills.hpp"

namespace qb::backtest {

struct Request {
    enum class Kind : std::uint8_t { New, Replace, Cancel } kind = Kind::New;
    Side side = Side::Buy;
    Price price = 0;
    Qty qty = 0;
    std::uint64_t decided = 0, lands = 0;
    bool operator==(const Request&) const = default;
};
struct Fill {
    std::uint64_t ts = 0;
    Side side = Side::Buy;
    Price price = 0;
    Qty qty = 0;
    Cause cause = Cause::Behind;
    bool operator==(const Fill&) const = default;
};

struct DeskConfig {
    std::uint64_t latency_ns = 100'000;
    le::RiskLimits risk;
    bool keep_requests = false;  // for tests: remember every decision
};

class OrderDesk {
public:
    struct Stats {
        std::uint64_t requests = 0;                 // sent to the exchange
        std::uint64_t risk[le::kRiskResults] = {};  // answers of the risk gate
        std::uint64_t refused = 0;                  // post-only and would trade at once, or a halt
        std::uint64_t too_late = 0;                 // cancels and replaces that lost the race
        std::uint64_t fills = 0, passive_shares = 0, closing_shares = 0;
        std::uint64_t by_cause[kCauses] = {};  // shares
        std::int64_t max_position = 0;         // the largest, long or short
    };

    explicit OrderDesk(const DeskConfig& c) : config_(c), gate_(c.risk, 1e9) {}

    // Takes one step from what is in the market towards `want`. `reference` is the
    // price that the risk gate measures its collar from.
    void decide(const le::Quotes& want, Price reference, std::uint64_t now) {
        const auto bid = [&] { step(Side::Buy, want.bid, want.bid_qty, reference, now); };
        const auto ask = [&] { step(Side::Sell, want.ask, want.ask_qty, reference, now); };
        // Moving up: the ask first. Otherwise our own two quotes could meet.
        const auto& a = resting(Side::Sell);
        if (want.ask_qty != 0 && a && want.ask > a->price) {
            ask();
            bid();
        } else {
            bid();
            ask();
        }
    }

    // The next request that reaches the exchange before `now`, or nothing. At the
    // very same nanosecond the real event goes first: we never win a tie.
    std::optional<Request> take_landing(std::uint64_t now) {
        std::optional<Request>* next = nullptr;
        for (auto& s : sent_)
            if (s && s->lands < now && (!next || s->lands < (*next)->lands)) next = &s;
        if (!next) return std::nullopt;
        const Request r = **next;
        next->reset();
        changed_ = true;
        return r;
    }

    // --- what the exchange answered ---
    void on_resting(const Request& r, std::uint64_t arrival) {
        auto& mine = orders_[le::index_of(r.side)];
        if (mine) gate_.release(r.side, mine->left);  // a replace: the old order is gone
        mine = RestingOrder{r.side, r.price, r.qty, arrival};
    }
    void on_refused(const Request& r) {  // post-only, and it would have traded at once
        ++stats_.refused;
        gate_.release(r.side, r.qty);
        drop(r.side);  // a refused replace takes the old order out as well
    }
    void on_too_late(const Request& r) {  // the order was filled while this was on its way
        ++stats_.too_late;
        if (r.kind == Request::Kind::Replace) gate_.release(r.side, r.qty);
    }
    void drop(Side side) {
        auto& mine = orders_[le::index_of(side)];
        if (!mine) return;
        gate_.release(side, mine->left);
        mine.reset();
        changed_ = true;
    }

    // Our resting order traded at its own price.
    void fill(Side side, Qty qty, Cause cause, std::uint64_t ts) {
        auto& mine = orders_[le::index_of(side)];
        const Price price = mine->price;
        mine->left -= qty;
        if (mine->left == 0) mine.reset();
        stats_.passive_shares += qty;
        book_fill(Fill{ts, side, price, qty, cause});
    }
    // Leaving a position at the end of the day: first ask the risk gate, then report
    // each trade, then give back what did not trade.
    bool may_close(Side side, Qty qty, Price price, Price reference, std::uint64_t ts) {
        return approved(side, qty, price, reference, ts);
    }
    void closed(Side side, Qty qty, Price price, std::uint64_t ts) {
        stats_.closing_shares += qty;
        book_fill(Fill{ts, side, price, qty, Cause::Closing});
    }
    void not_closed(Side side, Qty qty) { gate_.release(side, qty); }

    const std::optional<RestingOrder>& resting(Side s) const noexcept {
        return orders_[le::index_of(s)];
    }
    const std::optional<Request>& under_way(Side s) const noexcept {
        return sent_[le::index_of(s)];
    }
    bool idle() const noexcept { return !orders_[0] && !orders_[1] && !sent_[0] && !sent_[1]; }
    // True once after something about our own orders changed.
    bool take_changed() noexcept { return std::exchange(changed_, false); }

    std::int64_t position() const noexcept { return gate_.position(); }
    // In 1/10000 dollar, before fees.
    std::int64_t cash() const noexcept { return cash_; }
    const Stats& stats() const noexcept { return stats_; }
    const std::vector<Fill>& fills() const noexcept { return fills_; }
    const std::vector<Request>& requests() const noexcept { return requests_; }
    le::RiskGate& gate() noexcept { return gate_; }
    // A fingerprint of every decision and every fill, in order.
    std::uint64_t hash() const noexcept { return hash_; }

private:
    void step(Side side, Price price, Qty qty, Price reference, std::uint64_t now) {
        const auto& mine = resting(side);
        if (under_way(side)) return;  // one request at a time: wait for the answer
        if (!mine) {
            if (qty == 0 || meets_own(side, price)) return;
            if (approved(side, qty, price, reference, now))
                send({Request::Kind::New, side, price, qty, now, 0});
            return;
        }
        // Topping up after a small fill would cost our place in the queue, so wait
        // until less than half is left. le::Trader does the same.
        if (qty != 0 && price == mine->price && mine->left <= qty && mine->left >= (qty + 1) / 2)
            return;
        if (qty != 0 && !meets_own(side, price) && approved(side, qty, price, reference, now))
            return send({Request::Kind::Replace, side, price, qty, now, 0});
        // If the new price is refused, the old one is still wrong: take it out.
        gate_.on_cancel_sent(now);
        send({Request::Kind::Cancel, side, mine->price, 0, now, 0});
    }
    bool approved(Side side, Qty qty, Price price, Price reference, std::uint64_t now) {
        const le::RiskResult r = gate_.approve(side, qty, price, reference, now);
        ++stats_.risk[static_cast<std::size_t>(r)];
        return r == le::RiskResult::Ok;
    }
    // Would this price trade with our own order on the other side?
    bool meets_own(Side side, Price price) const {
        const Side other = le::opposite(side);
        const auto meets = [&](Price p) { return !worse(side, price, p); };
        const auto& sent = under_way(other);
        return (resting(other) && meets(resting(other)->price)) ||
               (sent && sent->kind != Request::Kind::Cancel && meets(sent->price));
    }
    void send(Request r) {
        r.lands = r.decided + config_.latency_ns;
        sent_[le::index_of(r.side)] = r;
        ++stats_.requests;
        mix(r.decided);
        mix(static_cast<std::uint64_t>(r.kind) << 8 | le::index_of(r.side));
        mix(static_cast<std::uint64_t>(r.price) << 32 | r.qty);
        if (config_.keep_requests) requests_.push_back(r);
    }
    void book_fill(const Fill& f) {
        gate_.on_fill(f.side, f.qty);
        const std::int64_t value = std::int64_t{f.price} * f.qty;
        cash_ += f.side == Side::Buy ? -value : value;
        ++stats_.fills;
        stats_.by_cause[static_cast<std::size_t>(f.cause)] += f.qty;
        stats_.max_position = std::max<std::int64_t>(stats_.max_position, std::llabs(position()));
        fills_.push_back(f);
        changed_ = true;
        mix(f.ts);
        mix(static_cast<std::uint64_t>(f.cause) << 8 | le::index_of(f.side));
        mix(static_cast<std::uint64_t>(f.price) << 32 | f.qty);
    }
    void mix(std::uint64_t v) noexcept {
        hash_ = (hash_ ^ v) * 0x100000001b3ULL;
        hash_ ^= hash_ >> 29;
    }

    DeskConfig config_;
    le::RiskGate gate_;
    std::array<std::optional<RestingOrder>, 2> orders_;
    std::array<std::optional<Request>, 2> sent_;
    bool changed_ = false;
    std::int64_t cash_ = 0;
    std::uint64_t hash_ = 0xcbf29ce484222325ULL;
    Stats stats_;
    std::vector<Fill> fills_;
    std::vector<Request> requests_;
};

}  // namespace qb::backtest
