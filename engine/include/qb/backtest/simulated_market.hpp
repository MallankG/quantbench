#pragma once
// The second way to run a strategy: LatencyEngine's matching engine with a crowd of
// made-up traders. Here our orders really are in the book, trades with them are real,
// and the crowd's idea of the fair price follows them. The traders are invented, so
// this tests how a strategy behaves. It says nothing about what it would earn.
//
// The strategy is given a book that holds only the OTHER traders' orders, just as in
// the past market, so the same code runs in both.
#include "le/demo/crowd.hpp"
#include "le/match/matching_engine.hpp"
#include "qb/backtest/backtester.hpp"

namespace qb::backtest {

struct CrowdConfig {
    std::uint64_t seed = 1;
    Price start = 426'500;
    std::uint64_t mean_gap_ns = 20'000'000;  // between two orders of the crowd
    std::size_t resting = 500;               // orders the crowd likes to have in the book
};

template <Strategy S>
class SimulatedMarket {
public:
    static constexpr le::OwnerId kUs = 50;
    static_assert(!le::demo::Crowd::owns(kUs));

    SimulatedMarket(const SessionConfig& c, S strategy, const CrowdConfig& crowd)
        : session_(c, std::move(strategy)),
          crowd_config_(crowd),
          engine_(1, kMaxOrders),
          others_(kMaxOrders),
          crowd_(crowd.seed, 0, crowd.start, crowd.resting),
          clock_(crowd.seed ^ 0xC0FFEE) {}

    void run() {
        const SessionConfig& c = session_.config();
        now_ = c.from > kNanos ? c.from - kNanos : 0;  // the book fills up before we may quote
        for (std::size_t i = 0; i < 3 * crowd_config_.resting; ++i)
            process(crowd_.next(now_, false));
        now_ = c.from;
        while (now_ < c.to + kNanos) {
            const std::uint64_t next = now_ + 1 + clock_() % (2 * crowd_config_.mean_gap_ns);
            session_.sample(next);
            while (const auto r = desk().take_landing(next)) land(*r);
            now_ = next;
            if (now_ >= c.to && desk().idle()) close_position();
            process(crowd_.next(now_, false));
        }
        session_.end(now_);
    }

    const Session<S>& session() const noexcept { return session_; }
    const OrderDesk& desk() const noexcept { return session_.desk(); }
    OrderDesk& desk() noexcept { return session_.desk(); }
    const le::MatchingEngine& engine() const noexcept { return engine_; }

private:
    static constexpr std::uint32_t kMaxOrders = 1U << 14;

    void process(const le::Command& c) {
        engine_.process(c, [this](const le::Event& e) {
            crowd_.on_event(e);
            on_engine(e);
        });
    }
    void on_engine(const le::Event& e) {
        Event out;
        out.ts = e.ts;
        out.order_id = e.order_id;
        out.qty = e.qty;
        switch (e.type) {
            case le::EventType::Rested:
            case le::EventType::Replenished:
                if (e.owner == kUs) return void(ours_[le::index_of(e.side)] = e.order_id);
                out.type = EventType::Add;
                if (e.type == le::EventType::Replenished) out.order_id = e.other_id;
                out.price = e.price;
                out.side = static_cast<std::uint8_t>(e.side);
                return publish(out, 0, true);
            case le::EventType::Canceled:
                if (!e.on_book || e.owner == kUs) return;
                out.type = EventType::Delete;
                out.qty = 0;
                return publish(out, 0, true);
            case le::EventType::Trade:
                if (e.owner == kUs) desk().fill(e.side, e.qty, Cause::Matched, e.ts);
                out.type = EventType::Execute;
                return publish(out, e.price, e.owner != kUs);
            default: return;  // answers to one trader, not public
        }
    }
    void publish(Event& e, Price trade_price, bool in_others_book) {
        e.seq = ++seq_;
        bool quote_changed = false;
        if (in_others_book)
            others_.apply(e, [&](const Quote&) { quote_changed = true; }, [](const Trade&) {});
        session_.after_event(e, others_, quote_changed, trade_price);
    }

    void land(const Request& r) {
        const bool alive = desk().resting(r.side).has_value();
        if (r.kind != Request::Kind::New && !alive) return desk().on_too_late(r);
        le::Command c;
        c.ts = r.lands;
        c.owner = kUs;
        c.side = r.side;
        if (alive) {  // a replace is a cancel and a new order in one step
            c.type = le::CmdType::Cancel;
            c.order_id = ours_[le::index_of(r.side)];
            process(c);
            if (r.kind == Request::Kind::Cancel) return desk().drop(r.side);
            c.type = le::CmdType::New;
            c.order_id = 0;
        }
        c.ord = le::OrdType::PostOnly;
        c.qty = r.qty;
        c.price = r.price;
        bool refused = false;
        engine_.process(c, [&](const le::Event& e) {
            refused |= e.type == le::EventType::Rejected;
            on_engine(e);
        });
        refused ? desk().on_refused(r) : desk().on_resting(r, seq_);
    }
    void close_position() {
        const std::int64_t held = desk().position();
        if (held == 0) return;
        le::Command c;
        c.ts = now_;
        c.owner = kUs;
        c.side = held > 0 ? Side::Sell : Side::Buy;
        c.ord = le::OrdType::Market;
        c.qty = static_cast<Qty>(
            std::min<std::int64_t>(std::llabs(held), session_.config().desk.risk.max_order_qty));
        const Price about = session_.reference();
        if (c.qty == 0 || !desk().may_close(c.side, c.qty, about, about, now_)) return;
        Qty left = c.qty;
        engine_.process(c, [&](const le::Event& e) {
            crowd_.on_event(e);
            if (e.type == le::EventType::Trade) {
                left -= e.qty;
                desk().closed(c.side, e.qty, e.price, now_);
            }
            on_engine(e);
        });
        desk().not_closed(c.side, left);
    }

    Session<S> session_;
    CrowdConfig crowd_config_;
    le::MatchingEngine engine_;
    BookBuilder others_;
    le::demo::Crowd crowd_;
    std::mt19937_64 clock_;
    OrderId ours_[2] = {0, 0};
    std::uint64_t seq_ = 0, now_ = 0;
};

}  // namespace qb::backtest
