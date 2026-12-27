#pragma once
// Writes tiny days by hand. Prices are in dollars, times in microseconds after 10:00.
#include <cmath>
#include <functional>
#include <random>

#include "le/demo/replay.hpp"
#include "qb/backtest/run.hpp"
#include "qb/backtest/simulated_market.hpp"
#include "qb/ingest/itch_reader.hpp"

namespace qb::backtest {

inline constexpr std::uint64_t kTen = 10 * 3600 * kNanos;
inline Price dollars(double d) { return static_cast<Price>(std::lround(d * 10'000)); }

struct Tape {
    std::vector<Event> events;
    std::uint64_t us = 0;  // time of the next event

    Tape& at(std::uint64_t t) {
        us = t;
        return *this;
    }
    Event& put(EventType type, OrderId id = 0, std::uint64_t qty = 0, double price = 0) {
        Event e;
        e.seq = events.size() + 1;
        e.ts = kTen + us * 1'000;
        e.type = type;
        e.order_id = id;
        e.qty = qty;
        e.price = dollars(price);
        events.push_back(e);
        return events.back();
    }
    void buy(OrderId id, std::uint64_t qty, double price) { put(EventType::Add, id, qty, price); }
    void sell(OrderId id, std::uint64_t qty, double price) {
        put(EventType::Add, id, qty, price).side = 1;
    }
    void trade(OrderId id, std::uint64_t qty) { put(EventType::Execute, id, qty); }
    void cancel(OrderId id, std::uint64_t qty) { put(EventType::Cancel, id, qty); }
    void remove(OrderId id) { put(EventType::Delete, id); }
    void replace(OrderId id, OrderId to, std::uint64_t qty, double price) {
        put(EventType::Replace, id, qty, price).aux = to;
    }
    void hidden(std::uint64_t qty, double price) { put(EventType::Hidden, 0, qty, price); }
    void state(char c) { put(EventType::Action).code = c; }
};

// Asks for the same quotes all the time, or for whatever `f` says.
struct Scripted {
    std::function<le::Quotes(const View&)> f;
    void on_event(const Event&, const View&) {}
    le::Quotes quotes(const View& v) const { return f(v); }
};
inline Scripted always(le::Quotes q) {
    return {[q](const View&) { return q; }};
}
inline le::Quotes bid(double price, Qty qty) { return {dollars(price), 0, qty, 0}; }
inline le::Quotes ask(double price, Qty qty) { return {0, dollars(price), 0, qty}; }

inline SessionConfig small_session(std::uint64_t latency_us = 10, FillRule rule = FillRule::Queue) {
    SessionConfig c;
    c.from = kTen;
    c.to = kTen + 3600 * kNanos;
    c.rule = rule;
    c.max_orders = 1U << 14;
    c.desk.latency_ns = latency_us * 1'000;
    c.desk.keep_requests = true;
    return c;
}
template <class S>
void play(Backtester<S>& b, const std::vector<Event>& events) {
    for (const Event& e : events) b.on_event(e);
}

// One stock of a made-up day.
inline std::vector<Event> made_up(std::uint64_t seed, unsigned minutes, const char* name = "BOLT") {
    const auto day = le::demo::make_day(seed, minutes);
    return events_of(day.data(), day.size(), name);
}

}  // namespace qb::backtest
