#pragma once
// Runs one strategy on one stock's day, one event at a time. Feed it Events in order
// with on_event(), then call finish(). It never looks ahead: it only has what it was fed.
//
// Order of work for an event at time t:
//   1. Requests that landed before t change our orders, judged by the book before t.
//   2. The event may fill our orders, judged by the book before the event.
//   3. The book takes in the event.
//   4. The strategy sees it. If a best price or size, or anything of ours, changed,
//      it may ask for new quotes. They land at t + latency.
//
// End of the session: quotes are pulled, and what is left is bought back or sold at
// the prices then shown on the other side, level by level, one latency later.
#include "qb/backtest/strategies.hpp"

namespace qb::backtest {

struct SessionConfig {
    std::uint64_t from = (9 * 60 + 31) * 60 * kNanos;  // quoting starts; after the opening auction
    std::uint64_t to = (15 * 60 + 55) * 60 * kNanos;   // quoting stops
    std::size_t curve_points = 500;
    FillRule rule = FillRule::Queue;
    DeskConfig desk;
    std::uint32_t max_orders = 1U << 19;  // in the real book at once; the busiest day had 216,000
};

struct CurvePoint {
    std::uint64_t ts = 0;
    std::int64_t value = 0;  // cash plus position at the mid price, 1/10000 dollar, before fees
    std::int64_t position = 0;
    std::uint64_t passive_shares = 0, closing_shares = 0;  // so far, for the fees
    Price mid = 0;
};

// What both kinds of market share: when to decide, when to stop, and the profit curve.
template <Strategy S>
class Session {
public:
    Session(const SessionConfig& c, S strategy)
        : config_(c), desk_(c.desk), strategy_(std::move(strategy)) {
        step_ =
            std::max<std::uint64_t>(1, (c.to - c.from) / std::max<std::size_t>(c.curve_points, 1));
        next_point_ = c.from;
    }

    // The state before the event at `now` is the state at every grid time up to it.
    void sample(std::uint64_t now) {
        for (; next_point_ <= now && next_point_ <= config_.to; next_point_ += step_)
            if (mid_ != 0) curve_.push_back(point(next_point_));
    }
    void after_event(const Event& e, const BookBuilder& market, bool quote_changed,
                     Price trade_price) {
        const View v{e.ts, market.bbo(), desk_.position(), market.trading(), trade_price, market};
        if (v.trading && v.bbo.two_sided() && v.bbo.bid < v.bbo.ask) {
            mid_ = v.bbo.bid + (v.bbo.ask - v.bbo.bid) / 2;
            // Collar reference: a slow average, so that one crazy book update cannot
            // move the reference together with the quote it should stop.
            if (quote_changed)
                reference_ = reference_ ? reference_ + (mid_ - reference_) / 16 : mid_;
        }
        if (!v.trading)  // halted: pull everything. Nothing can trade in between.
            for (const Side s : {Side::Buy, Side::Sell}) desk_.drop(s);
        strategy_.on_event(e, v);
        const bool mine_changed = desk_.take_changed();
        const bool open = v.trading && e.ts >= config_.from && e.ts < config_.to;
        if (!quote_changed && !mine_changed && open == was_open_) return;
        was_open_ = open;
        desk_.decide(open ? strategy_.quotes(v) : le::Quotes{}, reference_, e.ts);
    }
    // After the session: sells or buys back what is left at the prices now shown.
    void close_position(std::uint64_t ts, const BookBuilder& market, bool last_chance) {
        if (desk_.position() == 0 || !market.trading() || !market.book()) return;
        if (!last_chance) {
            if (ts < config_.to || !desk_.idle()) return;
            if (close_after_ == 0) close_after_ = ts + config_.desk.latency_ns;
            if (ts <= close_after_) return;
        }
        const Side side = desk_.position() > 0 ? Side::Sell : Side::Buy;
        std::uint64_t left = static_cast<std::uint64_t>(std::llabs(desk_.position()));
        market.book()->side(le::opposite(side)).for_each([&](std::int32_t key, const le::Level& l) {
            const Price price = le::key_to_price(le::opposite(side), key);
            for (std::uint64_t here = std::min(left, l.qty); here != 0;) {
                const Qty part = static_cast<Qty>(
                    std::min<std::uint64_t>(here, config_.desk.risk.max_order_qty));
                if (part == 0 || !desk_.may_close(side, part, price, reference_, ts)) return false;
                desk_.closed(side, part, price, ts);
                here -= part;
                left -= part;
            }
            return left != 0;
        });
    }
    void end(std::uint64_t ts) {
        sample(ts);
        curve_.push_back(point(ts));
    }

    const SessionConfig& config() const noexcept { return config_; }
    OrderDesk& desk() noexcept { return desk_; }
    const OrderDesk& desk() const noexcept { return desk_; }
    const S& strategy() const noexcept { return strategy_; }
    const std::vector<CurvePoint>& curve() const noexcept { return curve_; }
    Price mid() const noexcept { return mid_; }
    Price reference() const noexcept { return reference_; }

private:
    CurvePoint point(std::uint64_t ts) const {
        const auto& s = desk_.stats();
        return {ts,
                desk_.cash() + desk_.position() * mid_,
                desk_.position(),
                s.passive_shares,
                s.closing_shares,
                mid_};
    }

    SessionConfig config_;
    OrderDesk desk_;
    S strategy_;
    Price mid_ = 0, reference_ = 0;
    bool was_open_ = false;
    std::uint64_t close_after_ = 0;
    std::uint64_t step_ = 1, next_point_ = 0;
    std::vector<CurvePoint> curve_;
};

template <Strategy S>
class Backtester {
public:
    Backtester(const SessionConfig& c, S strategy)
        : session_(c, std::move(strategy)), book_(c.max_orders) {}

    void on_event(const Event& e) {
        session_.sample(e.ts);
        land(e.ts);
        session_.close_position(e.ts, book_.builder(), false);
        const Print print = book_.print(e);
        fill(print, e.ts);
        bool quote_changed = false;
        book_.apply(e, [&](const Quote&) { quote_changed = true; });
        const bool traded = print.kind == Print::Kind::Visible || print.kind == Print::Kind::Hidden;
        session_.after_event(e, book_.builder(), quote_changed, traded ? print.price : 0);
        last_ts_ = e.ts;
    }
    void finish() {
        for (const Side s : {Side::Buy, Side::Sell}) desk().drop(s);
        session_.close_position(last_ts_, book_.builder(), true);
        session_.end(last_ts_);
    }

    const Session<S>& session() const noexcept { return session_; }
    const OrderDesk& desk() const noexcept { return session_.desk(); }
    OrderDesk& desk() noexcept { return session_.desk(); }
    const QueueBook& book() const noexcept { return book_; }

private:
    void land(std::uint64_t now) {
        while (const auto r = desk().take_landing(now)) {
            const bool alive = desk().resting(r->side).has_value();
            if (r->kind != Request::Kind::New && !alive) {
                desk().on_too_late(*r);
            } else if (r->kind == Request::Kind::Cancel) {
                desk().drop(r->side);
            } else if (!book_.trading() || crosses(r->side, r->price)) {
                desk().on_refused(*r);
            } else {
                desk().on_resting(*r, book_.last_seq());
            }
        }
    }
    bool crosses(Side side, Price price) const {
        const le::Bbo b = book_.bbo();
        return side == Side::Buy ? b.ask_qty != 0 && price >= b.ask
                                 : b.bid_qty != 0 && price <= b.bid;
    }
    void fill(const Print& print, std::uint64_t ts) {
        if (!book_.trading() || print.qty == 0) return;
        for (const Side s : {Side::Buy, Side::Sell}) {
            const auto& mine = desk().resting(s);
            if (!mine) continue;
            if (const auto cause = reaches(session_.config().rule, *mine, print, book_))
                desk().fill(s, static_cast<Qty>(std::min<std::uint64_t>(mine->left, print.qty)),
                            *cause, ts);
        }
    }

    Session<S> session_;
    QueueBook book_;
    std::uint64_t last_ts_ = 0;
};

}  // namespace qb::backtest
