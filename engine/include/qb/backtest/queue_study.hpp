#pragma once
// What is a place in the queue worth? The test of Moallemi and Yuan (2016 draft, section 5):
// at random moments drop two tiny orders at the best price, one at the back of the queue
// and one at the very front, and see what becomes of them.
//
//   filled    by the queue rule of fills.hpp
//   canceled  when a better-priced order joins our side, or when all other orders at our
//             price are canceled and the price moves away. Worth 0
//   value     of a filled order: what we got for it, compared with the mid price one
//             minute later, in ticks, plus the exchange's rebate. The paper's numbers
//             contain a rebate of 0.3 ticks: its Table 3 only adds up that way.
//
// The orders are so small that they change nothing, so thousands can share one pass
// over the day. Each moment gets both orders, which makes their difference more exact.
//
// The same pass measures what the paper's formula needs (see queue_model.hpp).
#include <deque>
#include <random>

#include "qb/backtest/fills.hpp"

namespace qb::backtest {

struct QueueStudyConfig {
    std::size_t orders = 1'000;  // moments per day
    std::uint64_t from = 10 * 3600 * kNanos;
    std::uint64_t to = (15 * 60 + 30) * 60 * kNanos;
    std::uint64_t horizon = 60 * kNanos;  // when the value is read, after the fill
    double tick = 100;                    // one cent
    double rebate = 0.3;                  // ticks
    std::uint64_t seed = 1;
};

struct TestOrder {
    enum class End : std::uint8_t { Open, Filled, Outbid, Emptied } end = End::Open;
    RestingOrder order;
    bool front = false;
    double ahead = 0;        // shares in front of us at the start
    double half_spread = 0;  // ticks
    double value = 0;        // ticks, with the rebate
};

// What one stock did on one day, in the units of the paper's Table 1.
struct QueueInputs {
    double minutes = 0;
    std::vector<double> trade_sizes;       // market orders that did not move the price, both sides
    std::vector<double> cancel_fractions;  // of the best queue, for cancels that left some of it
    // Changes of a best price, as a waiting order on that side sees them: "away" means
    // the queue in front was used up (a seller's price went up), "towards" means that
    // somebody offered a better price. The value is how far the mid price had moved in
    // the "away" direction one minute later, in ticks.
    std::vector<double> jumps_away, jumps_towards;
    std::uint64_t away_by_cancel = 0;  // the queue was canceled in the end, not bought
    std::vector<double> minute_moves;  // of the mid price, in dollars
    double shares = 0, price = 0;      // traded while measuring; last mid price in dollars
};

inline bool is_cancel(EventType t) noexcept {
    return t == EventType::Cancel || t == EventType::Delete || t == EventType::Replace;
}
inline Price best(const le::Bbo& b, Side s) noexcept { return s == Side::Buy ? b.bid : b.ask; }
inline std::uint64_t best_qty(const le::Bbo& b, Side s) noexcept {
    return s == Side::Buy ? b.bid_qty : b.ask_qty;
}

class QueueStudy {
public:
    explicit QueueStudy(const QueueStudyConfig& c, std::uint32_t max_orders = 1U << 20)
        : config_(c), book_(max_orders), next_minute_(c.from) {
        std::mt19937_64 rng(c.seed);
        plan_.resize(c.orders);
        for (Moment& m : plan_)
            m = {c.from + rng() % (c.to - c.from), rng() % 2 ? Side::Buy : Side::Sell};
        std::sort(plan_.begin(), plan_.end(), [](auto& a, auto& b) { return a.ts < b.ts; });
    }

    void on_event(const Event& e) {
        // First everything that belongs to a time before this event.
        read_values(e.ts);
        while (next_ < plan_.size() && plan_[next_].ts < e.ts) place(plan_[next_++]);

        const Print print = book_.print(e);
        const le::Bbo before = book_.bbo();
        const bool normal = book_.trading() && before.two_sided() && before.bid < before.ask;
        const bool measuring = normal && e.ts >= config_.from && e.ts < config_.to;
        if (book_.trading()) settle_before(print, e.ts);
        if (measuring) measure_before(e, print, before);
        book_.apply(e);
        const le::Bbo after = book_.bbo();
        if (is_cancel(e.type)) settle_after(before, after);
        if (measuring) measure_after(e, print, before, after);
        if (book_.trading() && after.two_sided() && after.bid < after.ask)
            mid_ = (static_cast<double>(after.bid) + after.ask) / 2;
    }
    void finish() {
        read_values(~0ULL);
        close_market_order();
        // Whatever still waits never traded. It is worth nothing, like a canceled order.
        done_.insert(done_.end(), open_.begin(), open_.end());
        open_.clear();
        inputs_.minutes = static_cast<double>(config_.to - config_.from) / 60e9;
        inputs_.price = mid_ / 10'000;
    }

    const std::vector<TestOrder>& orders() const noexcept { return done_; }
    const QueueInputs& inputs() const noexcept { return inputs_; }
    const QueueBook& book() const noexcept { return book_; }

private:
    struct Moment {
        std::uint64_t ts;
        Side side;
    };
    struct Later {  // something whose worth is read one minute after it happened
        std::uint64_t due;
        double from;        // price
        double sign;        // +1: worth more when the mid price rises
        std::size_t order;  // an index into done_, or kNone
        std::vector<double>* list;
    };
    static constexpr std::size_t kNone = ~std::size_t{0};

    void place(const Moment& m) {
        const le::Bbo b = book_.bbo();
        if (!book_.trading() || !b.two_sided() || b.bid >= b.ask) return;
        TestOrder t;
        t.order = {m.side, best(b, m.side), 1, book_.last_seq()};
        t.half_spread = static_cast<double>(b.ask - b.bid) / 2 / config_.tick;
        t.ahead = static_cast<double>(best_qty(b, m.side));
        open_.push_back(t);
        t.order.arrival = kFront;
        t.front = true;
        t.ahead = 0;
        open_.push_back(t);
    }
    // Moves every open order for which `why` gives a reason to done_.
    template <class Why>
    void settle(Why&& why) {
        std::erase_if(open_, [&](TestOrder& t) {
            t.end = why(t.order);
            if (t.end == TestOrder::End::Open) return false;
            done_.push_back(t);
            return true;
        });
    }
    void settle_before(const Print& print, std::uint64_t ts) {
        settle([&](const RestingOrder& o) {
            if (reaches(FillRule::Queue, o, print, book_)) {
                later_.push_back({ts + config_.horizon, static_cast<double>(o.price),
                                  o.side == Side::Buy ? 1.0 : -1.0, done_.size(), nullptr});
                return TestOrder::End::Filled;
            }
            const bool outbid = print.kind == Print::Kind::Post && print.side == o.side &&
                                worse(o.side, o.price, print.price);
            return outbid ? TestOrder::End::Outbid : TestOrder::End::Open;
        });
    }
    // A cancel took the last real order at our price, and the best price is worse now.
    // When a TRADE took the last one we are alone at the front and wait on.
    void settle_after(const le::Bbo& before, const le::Bbo& after) {
        if (before == after) return;
        settle([&](const RestingOrder& o) {
            const bool emptied = best(before, o.side) == o.price && best(after, o.side) != o.price;
            return emptied ? TestOrder::End::Emptied : TestOrder::End::Open;
        });
    }
    void read_values(std::uint64_t now) {
        for (; !later_.empty() && later_.front().due < now; later_.pop_front()) {
            const Later& l = later_.front();
            const double ticks = l.sign * (mid_ - l.from) / config_.tick;
            if (l.order != kNone) done_[l.order].value = ticks + config_.rebate;
            else l.list->push_back(ticks);
        }
        for (; next_minute_ < now && next_minute_ <= config_.to; next_minute_ += 60 * kNanos) {
            if (minute_mid_ != 0) inputs_.minute_moves.push_back((mid_ - minute_mid_) / 10'000);
            minute_mid_ = mid_;
        }
    }

    // --- the inputs of the formula ---
    void measure_before(const Event& e, const Print& print, const le::Bbo& before) {
        if (print.kind == Print::Kind::Visible) {
            inputs_.shares += static_cast<double>(print.qty);
            // Trades on one side within 2 ms of each other were one market order.
            if (order_qty_ != 0 && (print.side != order_side_ || e.ts - order_ts_ > 2'000'000))
                close_market_order();
            if (order_qty_ == 0) order_start_ = best(before, print.side);
            order_side_ = print.side;
            order_ts_ = e.ts;
            order_qty_ += static_cast<double>(print.qty);
        } else if (print.kind == Print::Kind::Hidden) {
            inputs_.shares += static_cast<double>(print.qty);
        } else if (is_cancel(e.type)) {
            const le::OrderNode* o = book_.order(e.order_id);
            if (!o || o->price != best(before, o->side)) return;
            const auto queue = static_cast<double>(best_qty(before, o->side));
            const auto gone = static_cast<double>(e.type == EventType::Cancel ? e.qty : o->qty);
            if (gone < queue) inputs_.cancel_fractions.push_back(gone / queue);
        }
    }
    void measure_after(const Event& e, const Print& print, const le::Bbo& before,
                       const le::Bbo& after) {
        if (print.kind == Print::Kind::Visible) order_end_ = best(after, print.side);
        if (!after.two_sided()) return;
        for (const Side s : {Side::Buy, Side::Sell}) {
            const Price was = best(before, s), now = best(after, s);
            auto& last = last_jump_[le::index_of(s)];
            if (was == now || last == e.ts) continue;  // one sweep through many prices is one jump
            last = e.ts;
            const bool away = worse(s, now, was);
            if (away && is_cancel(e.type)) ++inputs_.away_by_cancel;
            later_.push_back({e.ts + config_.horizon,
                              (static_cast<double>(before.bid) + before.ask) / 2,
                              s == Side::Sell ? 1.0 : -1.0, kNone,
                              away ? &inputs_.jumps_away : &inputs_.jumps_towards});
        }
    }
    void close_market_order() {
        if (order_qty_ != 0 && order_end_ == order_start_)
            inputs_.trade_sizes.push_back(order_qty_);
        order_qty_ = 0;
    }

    QueueStudyConfig config_;
    QueueBook book_;
    std::vector<Moment> plan_;
    std::size_t next_ = 0;
    std::vector<TestOrder> open_, done_;
    std::deque<Later> later_;
    double mid_ = 0;

    QueueInputs inputs_;
    std::uint64_t next_minute_ = 0, last_jump_[2] = {0, 0}, order_ts_ = 0;
    double minute_mid_ = 0, order_qty_ = 0;
    Side order_side_ = Side::Buy;
    Price order_start_ = 0, order_end_ = 0;
};

}  // namespace qb::backtest
