#pragma once
// When would an order of ours have traded? Ours is not in the data, so this file
// decides it from what happened to the real orders around it.
//
// Every real order gets an arrival number: the `seq` of the message that added it.
// Ours gets the seq of the last message before it landed. At one price the lower
// number trades first. Cancels ahead of us need no work: those orders are gone, so
// they can no longer trade before us.
//
// The "queue" rule, for one event at a time:
//   Behind   a real order that should trade AFTER ours was hit (same price and a
//            later arrival, or a worse price). Ours would have been hit first.
//   Through  the market traded at a worse price than ours. That buyer or seller
//            would have found our better price first.
//   Posted   somebody posted an order on the other side at our price or through it.
//            With ours in the book it would have traded, not rested. Without this
//            rule a price that slips past us WITHOUT a trade would never fill us,
//            and those are the fills that lose money. So leaving it out flatters.
//   Hidden   a hidden order traded exactly at our price while no visible order was
//            ahead of us. Visible goes before hidden at the same price, so ours was
//            next. If somebody is ahead of us and did not trade, neither did we.
// The "strict" rule counts Through only. It can never fill more than "queue".
//
// Shares: an event of q shares gives us at most q, never more than we have left.
// Auction trades never fill us: orders are pulled whenever the stock is not in
// normal trading, because our size could have changed the auction price itself.
#include <optional>
#include <vector>

#include "qb/ingest/book_builder.hpp"

namespace qb::backtest {

using le::Qty;

enum class FillRule : std::uint8_t { Queue, Strict };
// Matched: the simulated market traded with us for real. Closing: we traded with the
// market, to leave a position at the end.
enum class Cause : std::uint8_t { Behind, Through, Posted, Hidden, Matched, Closing };
inline constexpr std::size_t kCauses = 6;
inline const char* cause_name(Cause c) noexcept {
    static constexpr const char* names[kCauses] = {"behind", "through", "posted",
                                                   "hidden", "matched", "closing"};
    return names[static_cast<std::size_t>(c)];
}

inline constexpr std::uint64_t kFront = 0;  // arrival number of an order ahead of everybody

struct RestingOrder {
    Side side = Side::Buy;
    Price price = 0;
    Qty left = 0;
    std::uint64_t arrival = kFront;
};

// Is `a` a worse price than `b` for an order on this side? Lower bid, higher ask.
constexpr bool worse(Side side, Price a, Price b) noexcept {
    return le::price_to_key(side, a) < le::price_to_key(side, b);
}

// What one event did, as far as fills are concerned. Read BEFORE the book changes,
// because an execution names only the order id.
struct Print {
    enum class Kind : std::uint8_t { None, Visible, Hidden, Post } kind = Kind::None;
    Side side = Side::Buy;      // of the real order that rested (or was posted)
    Price price = 0;            // the trade price (Post: the order's price)
    Price level = 0;            // the resting order's own price
    std::uint64_t arrival = 0;  // the resting order's
    std::uint64_t qty = 0;
};

// The real book, plus the arrival number of each order in it.
class QueueBook {
public:
    explicit QueueBook(std::uint32_t max_orders = 1U << 20)
        : builder_(max_orders), arrival_(static_cast<std::size_t>(max_orders) + 1) {}

    Print print(const Event& e) const {
        Print p;
        p.price = e.price;
        p.level = e.price;
        p.qty = e.qty;
        if (e.type == EventType::Hidden) {
            // Nasdaq always says "buy" here, so the side tells us nothing.
            p.kind = Print::Kind::Hidden;
        } else if (e.type == EventType::Add) {
            p.kind = Print::Kind::Post;
            p.side = static_cast<Side>(e.side);
        } else if (e.type == EventType::Replace) {
            if (const le::OrderNode* o = order(e.order_id)) {
                p.kind = Print::Kind::Post;
                p.side = o->side;
            }
        } else if (e.type == EventType::Execute || (e.type == EventType::ExecuteAt && e.flag)) {
            if (const le::OrderNode* o = order(e.order_id)) {
                p.kind = Print::Kind::Visible;
                p.side = o->side;
                p.level = o->price;
                if (e.type == EventType::Execute) p.price = o->price;
                p.arrival = arrival_[slot(o)];
            }
        }
        return p;
    }

    template <class OnQuote>
    void apply(const Event& e, OnQuote&& on_quote) {
        builder_.apply(e, on_quote, [](const Trade&) {});
        seq_ = e.seq;
        if (e.type != EventType::Add && e.type != EventType::Replace) return;
        if (const le::OrderNode* o = order(e.type == EventType::Add ? e.order_id : e.aux))
            arrival_[slot(o)] = e.seq;
    }
    void apply(const Event& e) {
        apply(e, [](const Quote&) {});
    }

    // Visits the real orders at this price, oldest first: f(node, arrival).
    template <class F>
    void for_each_at(Side side, Price price, F&& f) const {
        const le::Book* b = builder_.book();
        if (!b) return;
        const std::int32_t key = le::price_to_key(side, price);
        b->side(side).for_each([&](std::int32_t k, const le::Level& level) {
            if (k == key)
                for (le::OrderIdx i = level.head; i != le::kNil; i = pool()[i].next)
                    f(pool()[i], arrival_[i]);
            return k > key;
        });
    }
    std::uint64_t shares_ahead(const RestingOrder& mine) const {
        std::uint64_t ahead = 0;
        for_each_at(mine.side, mine.price, [&](const le::OrderNode& o, std::uint64_t arrival) {
            if (arrival <= mine.arrival) ahead += o.qty;
        });
        return ahead;
    }

    // The real order with this id, or nullptr.
    const le::OrderNode* order(OrderId id) const noexcept { return builder_.market().order(id); }
    const BookBuilder& builder() const noexcept { return builder_; }
    le::Bbo bbo() const noexcept { return builder_.bbo(); }
    bool trading() const noexcept { return builder_.trading(); }
    std::uint64_t last_seq() const noexcept { return seq_; }  // arrival number for a new order

private:
    const le::OrderPool& pool() const noexcept { return builder_.market().pool(); }
    std::size_t slot(const le::OrderNode* o) const noexcept {
        return static_cast<std::size_t>(o - &pool()[0]);
    }

    BookBuilder builder_;
    std::vector<std::uint64_t> arrival_;  // one per slot of the book's order pool
    std::uint64_t seq_ = 0;
};

// Would this print have reached our order, and why? Says nothing about how many shares.
inline std::optional<Cause> reaches(FillRule rule, const RestingOrder& mine, const Print& p,
                                    const QueueBook& book) {
    if (p.kind == Print::Kind::None) return std::nullopt;
    if (p.kind == Print::Kind::Post) {
        if (rule == FillRule::Strict || p.side == mine.side) return std::nullopt;
        if (worse(mine.side, mine.price, p.price)) return std::nullopt;  // they do not meet
        return Cause::Posted;
    }
    if (worse(mine.side, p.price, mine.price)) return Cause::Through;
    if (rule == FillRule::Strict) return std::nullopt;
    if (p.kind == Print::Kind::Visible) {
        if (p.side != mine.side) return std::nullopt;
        if (worse(mine.side, p.level, mine.price)) return Cause::Behind;
        if (p.level == mine.price && p.arrival > mine.arrival) return Cause::Behind;
        return std::nullopt;
    }
    if (p.price == mine.price && book.shares_ahead(mine) == 0) return Cause::Hidden;
    return std::nullopt;
}

}  // namespace qb::backtest
