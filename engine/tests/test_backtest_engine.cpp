// Rules that must hold on any day: no peeking, repeatable, risk first, nothing lost.
#include <gtest/gtest.h>

#include <list>
#include <map>

#include "backtest_tape.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

// The slow, obvious version of the queue: every price is a list, and our order really
// stands in it. Nothing is shared with the fast version but the event.
class SlowQueue {
public:
    SlowQueue(FillRule rule, Side side, Price price, Qty qty)
        : rule_(rule), side_(side), price_(price), left_(qty) {}

    void join(bool front) {
        auto& q = levels_[{side_, price_}];
        front ? q.push_front({kMine, left_}) : q.push_back({kMine, left_});
        joined_ = true;
    }
    void on_event(const Event& e) {
        switch (e.type) {
            case EventType::Add: add(e.order_id, static_cast<Side>(e.side), e.price, e.qty); break;
            case EventType::Replace: {
                const Side s = where_.at(e.order_id).first;
                erase(e.order_id);
                add(e.aux, s, e.price, e.qty);
                break;
            }
            case EventType::Delete: erase(e.order_id); break;
            case EventType::Cancel: shrink(e.order_id, e.qty); break;
            case EventType::Execute: {
                const auto [s, p] = where_.at(e.order_id);
                const bool lower = s == side_ && beats(price_, p);
                if (beats(price_, p) || (rule_ == FillRule::Queue && (lower || behind(e.order_id))))
                    fill(e.qty);
                shrink(e.order_id, e.qty);
                break;
            }
            default: break;
        }
    }
    std::uint64_t filled() const { return filled_; }

private:
    static constexpr OrderId kMine = ~0ULL;
    struct Entry {
        OrderId id;
        std::uint64_t qty;
    };
    bool beats(Price a, Price b) const { return side_ == Side::Buy ? a > b : a < b; }
    bool behind(OrderId id) const {
        const auto [s, p] = where_.at(id);
        if (s != side_ || p != price_) return false;
        for (const Entry& e : levels_.at({s, p})) {
            if (e.id == kMine) return true;
            if (e.id == id) return false;
        }
        return false;
    }
    void fill(std::uint64_t q) {
        if (!joined_) return;
        const std::uint64_t mine = std::min(q, left_);
        left_ -= mine;
        filled_ += mine;
    }
    void add(OrderId id, Side s, Price p, std::uint64_t q) {
        if (rule_ == FillRule::Queue && s != side_ && !beats(p, price_)) fill(q);
        levels_[{s, p}].push_back({id, q});
        where_[id] = {s, p};
    }
    void erase(OrderId id) {
        levels_.at(where_.at(id)).remove_if([&](const Entry& e) { return e.id == id; });
        where_.erase(id);
    }
    void shrink(OrderId id, std::uint64_t q) {
        for (Entry& e : levels_.at(where_.at(id)))
            if (e.id == id && (e.qty -= q) == 0) return erase(id);
    }

    FillRule rule_;
    Side side_;
    Price price_;
    std::uint64_t left_, filled_ = 0;
    bool joined_ = false;
    std::map<std::pair<Side, Price>, std::list<Entry>> levels_;
    std::map<OrderId, std::pair<Side, Price>> where_;
};

// Shares that one order gets when it is left alone from event `from` to the end.
std::uint64_t fast_fill(const std::vector<Event>& day, std::size_t from, FillRule rule,
                        RestingOrder o, bool front) {
    QueueBook book(1U << 14);
    std::uint64_t filled = 0;
    for (std::size_t i = 0; i < day.size(); ++i) {
        if (i == from) o.arrival = front ? kFront : book.last_seq();
        const Print p = book.print(day[i]);
        if (i >= from && o.left != 0 && reaches(rule, o, p, book)) {
            const auto q = static_cast<Qty>(std::min<std::uint64_t>(o.left, p.qty));
            o.left -= q;
            filled += q;
        }
        book.apply(day[i]);
    }
    return filled;
}

TEST(BacktestQueue, FastAndSlowAgreeAndStrictNeverFillsMore) {
    std::mt19937_64 rng(11);
    int partial = 0, more = 0;
    for (std::uint64_t seed = 1; seed <= 4; ++seed) {
        std::vector<Event> day = made_up(seed, 2);
        // Continuous trading only: the fill rules are not used in auctions.
        const auto open = std::find_if(day.begin(), day.end(),
                                       [](const Event& e) { return e.type == EventType::Cross; });
        ASSERT_NE(open, day.end());
        const auto first = static_cast<std::size_t>(open - day.begin()) + 1;
        for (int i = 0; i < 60; ++i) {
            const std::size_t from = first + rng() % (day.size() - first);
            QueueBook book(1U << 14);
            for (std::size_t k = 0; k < from; ++k) book.apply(day[k]);
            const Side side = rng() % 2 ? Side::Buy : Side::Sell;
            const le::Bbo b = book.bbo();
            const int step = static_cast<int>(rng() % 3) - 1;  // one better, at the best, one worse
            Price price = side == Side::Buy ? b.bid - step * 100 : b.ask + step * 100;
            if (price <= b.bid && side == Side::Sell) price = b.ask;
            if (price >= b.ask && side == Side::Buy) price = b.bid;
            const RestingOrder o{side, price, static_cast<Qty>(1 + rng() % 5'000), 0};
            const bool front = rng() % 2;
            std::uint64_t got[2];
            for (const FillRule rule : {FillRule::Queue, FillRule::Strict}) {
                SlowQueue slow(rule, side, price, o.left);
                for (std::size_t k = 0; k < day.size(); ++k) {
                    if (k == from) slow.join(front);
                    slow.on_event(day[k]);
                }
                got[static_cast<int>(rule)] = fast_fill(day, from, rule, o, front);
                ASSERT_EQ(got[static_cast<int>(rule)], slow.filled()) << seed << ' ' << i;
            }
            ASSERT_LE(got[1], got[0]);
            partial += got[0] != 0 && got[0] < o.left;
            more += got[1] < got[0];
        }
    }
    // Make sure that the test tests something.
    EXPECT_GT(partial, 5);
    EXPECT_GT(more, 20);
}

BacktestRequest request(const std::string& strategy) {
    BacktestRequest r;
    r.strategy = strategy;
    r.from = "09:31";
    r.to = "09:39";
    r.half_spread = 0.01;
    r.gamma = 0.0005;
    return r;
}
const char* const kStrategies[] = {"maker", "maker_ofi", "avellaneda_stoikov"};

TEST(BacktestEngine, DecisionsNeverUseTheFuture) {
    const std::vector<Event> day = made_up(3, 10);
    const std::uint64_t cut = (9 * 3600 + 35 * 60) * kNanos;
    // After the cut everything is different: another day's events, prices and all.
    std::vector<Event> other;
    for (const Event& e : day)
        if (e.ts < cut) other.push_back(e);
    const std::size_t same = other.size();
    for (std::uint64_t id = 1; id < 2'000; ++id) {
        Event e;
        e.seq = other.back().seq + 1;
        e.ts = cut + id * 1'000'000;
        e.order_id = 1ULL << 60 | id;
        e.qty = 100 * (1 + id % 7);
        e.side = id % 2;
        e.price = static_cast<Price>(300'000 + (id % 2) * 1'000 + (id * 37 % 50) * 100);
        other.push_back(e);
    }
    ASSERT_GT(same, 5'000U);
    for (const char* name : kStrategies) {
        const BacktestRequest r = request(name);
        SessionConfig c = r.session();
        c.desk.keep_requests = true;
        const auto decisions = [&](const std::vector<Event>& events) {
            return with_strategy(r, [&](auto s) {
                Backtester<decltype(s)> b(c, std::move(s));
                play(b, events);
                b.finish();
                auto out = b.desk().requests();
                std::erase_if(out, [&](const Request& q) { return q.decided >= cut; });
                std::vector<Fill> fills = b.desk().fills();
                std::erase_if(fills, [&](const Fill& f) { return f.ts >= cut; });
                return std::pair{out, fills};
            });
        };
        const auto a = decisions(day), b = decisions(other);
        EXPECT_GT(a.first.size(), 50U) << name;
        EXPECT_GT(a.second.size(), 3U) << name;
        EXPECT_EQ(a, b) << name;
    }
}
TEST(BacktestEngine, SameInputSameHash) {
    const std::vector<Event> day = made_up(5, 10), another = made_up(6, 10);
    const auto scan = [](const std::vector<Event>& d) {
        return [&d](auto&& f) {
            for (const Event& e : d) f(e);
        };
    };
    for (const char* name : kStrategies) {
        BacktestRequest r = request(name);
        const auto a = run_backtest(scan(day), r), b = run_backtest(scan(day), r);
        EXPECT_EQ(a.hash, b.hash);
        EXPECT_EQ(a.gross, b.gross);
        EXPECT_NE(a.hash, run_backtest(scan(another), r).hash);
        r.latency_us = 5'000;
        EXPECT_NE(a.hash, run_backtest(scan(day), r).hash);
    }
}
TEST(BacktestEngine, MoneyAndSharesAddUp) {
    for (std::uint64_t seed = 1; seed <= 3; ++seed) {
        const std::vector<Event> day = made_up(seed, 10);
        for (const char* name : kStrategies) {
            const auto r = run_backtest(
                [&](auto&& f) {
                    for (const Event& e : day) f(e);
                },
                request(name));
            std::int64_t cash = 0, held = 0;
            std::uint64_t passive = 0, closing = 0, causes = 0;
            for (const Fill& f : r.fills) {
                const std::int64_t signed_qty = f.side == Side::Buy ? f.qty : -std::int64_t{f.qty};
                cash -= signed_qty * f.price;
                held += signed_qty;
                (f.cause == Cause::Closing ? closing : passive) += f.qty;
                EXPECT_LE(std::llabs(held), r.request.max_position) << name;
            }
            for (const auto q : r.stats.by_cause) causes += q;
            EXPECT_EQ(held, 0) << name;  // closed at the end
            EXPECT_EQ(r.left_over, 0);
            EXPECT_EQ(cash, r.gross);
            EXPECT_EQ(causes, passive + closing);
            EXPECT_EQ(r.stats.passive_shares, passive);
            EXPECT_GT(passive, 0U) << name;
            EXPECT_NEAR(r.pnl_before - r.pnl_after,
                        static_cast<double>(passive) * 0.001 + static_cast<double>(closing) * 0.004,
                        1e-9);
            EXPECT_LE(r.curve.size(), 600U);
            EXPECT_EQ(r.curve.back().value, r.gross);
        }
    }
}

// A strategy that is out of control. Every wish is legal for it, and none for the gate.
std::uint64_t blocked(le::RiskResult why, le::RiskLimits limits, le::Quotes want,
                      bool kill = false) {
    Tape t;
    t.at(0).sell(1, 500, 10.02);
    t.buy(2, 300, 10.00);
    for (std::uint64_t i = 1; i < 200; ++i) {
        t.at(20 * i).buy(100 + i, 100, 10.00);
        t.trade(100 + i, 100);
    }
    SessionConfig c = small_session();
    c.desk.risk = limits;
    Backtester<Scripted> b(
        c, {[&](const View& v) { return v.bbo.two_sided() ? want : le::Quotes{}; }});
    if (kill) b.desk().gate().kill();
    play(b, t.events);
    std::uint64_t others = 0;
    for (std::size_t i = 1; i < le::kRiskResults; ++i)
        if (i != static_cast<std::size_t>(why)) others += b.desk().stats().risk[i];
    EXPECT_EQ(others, 0U);
    EXPECT_LE(b.desk().stats().max_position, limits.max_position);
    if (why != le::RiskResult::Position && why != le::RiskResult::RateLimit) {
        EXPECT_EQ(b.desk().stats().requests, 0U);
        EXPECT_TRUE(b.desk().fills().empty());
    }
    return b.desk().stats().risk[static_cast<std::size_t>(why)];
}
TEST(BacktestEngine, TheRiskGateHasTheLastWord) {
    const le::RiskLimits l{.max_order_qty = 100, .max_position = 300, .collar = 1'000};
    EXPECT_GT(blocked(le::RiskResult::OrderQty, l, bid(10.00, 101)), 0U);
    EXPECT_GT(blocked(le::RiskResult::PriceCollar, l, bid(9.80, 100)), 0U);
    EXPECT_GT(blocked(le::RiskResult::Position, l, bid(10.00, 100)), 0U);
    EXPECT_GT(blocked(le::RiskResult::KillSwitch, l, bid(10.00, 100), true), 0U);
    le::RiskLimits slow = l;
    slow.max_position = 1'000'000;
    slow.messages_per_second = 1;
    slow.burst = 3;
    EXPECT_GT(blocked(le::RiskResult::RateLimit, slow, bid(10.00, 100)), 0U);
}
TEST(BacktestEngine, ReplacesDoNotLeakOpenShares) {
    // Requests, refusals and lost races for a whole day. At the end nothing may be open.
    const std::vector<Event> day = made_up(9, 10);
    BacktestRequest r = request("maker");
    r.latency_us = 20'000;  // slow, so that many requests come too late
    Backtester<Maker> b(r.session(), Maker(maker_params(r)));
    play(b, day);
    EXPECT_GT(b.desk().stats().too_late, 0U);
    EXPECT_GT(b.desk().stats().refused, 0U);
    for (const Side s : {Side::Buy, Side::Sell}) {
        EXPECT_FALSE(b.desk().resting(s));
        EXPECT_FALSE(b.desk().under_way(s));
        EXPECT_EQ(b.desk().gate().open(s), 0);
    }
}

TEST(BacktestEngine, NonsenseDoesNotBreakIt) {
    // Unknown orders, sizes of 0, wild prices, sides mixed up. The answer means nothing,
    // but there must be no crash, and the shares must still add up.
    std::mt19937_64 rng(13);
    for (const char* name : kStrategies) {
        BacktestRequest r = request(name);
        r.latency_us = 1;
        with_strategy(r, [&](auto s) {
            Backtester<decltype(s)> b(r.session(), std::move(s));
            std::uint64_t ts = r.session().from;
            for (std::uint64_t i = 1; i < 100'000; ++i) {
                Event e;
                e.seq = i;
                e.ts = ts += rng() % 2'000'000;
                e.type = static_cast<EventType>(1 + rng() % 8);
                if (rng() % 500 == 0) e.type = EventType::Action, e.code = "THPQ"[rng() % 4];
                e.order_id = rng() % 300;
                e.aux = rng() % 300;
                e.qty = rng() % 4 * 50;
                e.side = rng() % 2;
                e.flag = rng() % 2;
                const std::uint64_t wild = rng() % 100;
                e.price = wild == 0   ? 2'000'000'000
                          : wild == 1 ? 1
                                      : static_cast<Price>(500'000 + 100 * (rng() % 20));
                b.on_event(e);
            }
            b.finish();
            std::int64_t held = 0;
            for (const Fill& f : b.desk().fills()) {
                EXPECT_GT(f.qty, 0U);
                held += f.side == Side::Buy ? f.qty : -std::int64_t{f.qty};
            }
            EXPECT_EQ(held, b.desk().position());
            return 0;
        });
    }
}

// --------------------------------------------------------------- strategies

TEST(BacktestStrategies, OrderFlowByHand) {
    const auto flow = [](le::Bbo a, le::Bbo b) { return OrderFlowSignal::added(a, b); };
    const le::Bbo was{100'000, 100'100, 500, 300};
    EXPECT_EQ(flow(was, {100'000, 100'100, 700, 300}), 200);  // buyers added 200
    EXPECT_EQ(flow(was, {100'000, 100'100, 500, 100}), 200);  // 200 of the sellers left or traded
    EXPECT_EQ(flow(was, {100'100, 100'200, 50, 80}),
              50 + 300);  // up a cent: new queue + old one gone
    EXPECT_EQ(flow(was, {99'900, 100'000, 40, 60}), -500 - 60);  // down a cent
}
TEST(BacktestStrategies, TheSignalMovesTheFairPriceAndNothingElse) {
    const BookBuilder market(16);
    const View v{0, {100'000, 101'000, 500, 500}, 0, true, 0, market};
    const le::MakerParams p{
        .quote_qty = 100, .half_spread = 300, .skew_per_100 = 0, .max_position = 1'000};
    double move = 0;
    const auto signal = [&](const Event&, const BookBuilder&) { return move; };
    MakerWithSignal s(p, signal);
    const auto quotes = [&](double m) {
        move = m;
        s.on_event(Event{}, v);
        return s.quotes(v);
    };
    EXPECT_EQ(quotes(0), le::make_quotes(v.bbo, 0, p));
    // Fair price 10.05, half width 0.03: 10.02 and 10.08. Up a cent: 10.03 and 10.09.
    EXPECT_EQ(quotes(100), (le::Quotes{100'300, 100'900, 100, 100}));
    // Pushed far up, the bid still stays below the best ask.
    EXPECT_LT(quotes(900).bid, v.bbo.ask);
    EXPECT_GT(quotes(-900).ask, v.bbo.bid);
    EXPECT_EQ(quotes(std::nan("")), le::Quotes{});
    EXPECT_EQ(quotes(5'000), le::Quotes{});  // 5% is not a prediction, it is a bug
}
TEST(BacktestStrategies, AvellanedaStoikovByHand) {
    // gamma 0.01 per lot, sigma 0.01 dollars, 1,000 s left, k = 100:
    // shift 0.01 * 0.0001 * 1000 = 0.001 dollars per lot
    // width 0.001 + 200 * ln(1.0001) = 0.020999 dollars
    EXPECT_NEAR(AvellanedaStoikov::shift_per_unit(0.01, 0.01, 1'000), 0.001, 1e-12);
    EXPECT_NEAR(AvellanedaStoikov::width(0.01, 0.01, 1'000, 100), 0.020999, 1e-6);
    const BookBuilder market(16);
    AvellanedaStoikovMaker s({.quote_qty = 100,
                              .max_position = 1'000,
                              .gamma = 0.01,
                              .sigma = 0.01,
                              .k = 100,
                              .end = 1'000 * kNanos});
    // Mid price 10.03, whatever the sizes. Half width 0.0105: 10.0195 down to 10.01, and up.
    const View flat{0, {100'000, 100'600, 900, 100}, 0, true, 0, market};
    EXPECT_EQ(s.quotes(flat), (le::Quotes{100'100, 100'500, 100, 100}));
    // Ten lots held: 0.01 lower, and no more buying.
    const View long_{0, {100'000, 100'600, 900, 100}, 1'000, true, 0, market};
    EXPECT_EQ(s.quotes(long_), (le::Quotes{100'000, 100'400, 0, 100}));
}
TEST(BacktestStrategies, TheEstimatorFindsWhatWasPutIn) {
    // A price that moves 1 cent up or down each second, and market orders that reach a
    // distance drawn from exp(-k * distance) with k = 200 per dollar.
    std::mt19937_64 rng(4);
    std::exponential_distribution<double> reach(200);
    const BookBuilder market(16);
    MarketEstimator m;
    Price mid = 500'000;
    for (std::uint64_t s = 1; s <= 5'000; ++s) {
        mid += rng() % 2 ? 100 : -100;
        Event e;
        e.ts = s * kNanos + 1'000;
        const le::Bbo b{mid - 50, mid + 50, 100, 100};
        m.on_event(e, View{e.ts, b, 0, true, 0, market});
        e.ts += 1'000;
        const auto price = static_cast<Price>(std::lround(mid + 10'000 * reach(rng)));
        m.on_event(e, View{e.ts, b, 0, true, price, market});
    }
    ASSERT_TRUE(m.ready());
    EXPECT_NEAR(m.sigma(), 0.01, 1e-6);
    EXPECT_NEAR(m.k(), 200, 20);
}
}  // namespace
