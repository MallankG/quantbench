#pragma once
// Proves that a day in the database is the day in Nasdaq's file.
#include <queue>
#include <stdexcept>
#include <string>
#include <tuple>

#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/database.hpp"

namespace qb {

// Shares resting at one price, 0 when nobody is there. `key` as in the ladder:
// bigger is better.
inline std::uint64_t shares_at(const le::SideLadder& side, std::int32_t key) {
    if (side.empty() || key > side.best_key()) return 0;
    std::int32_t at = side.best_key();
    const le::Level* level = &side.best_level();
    // Start one cent better than `key`, not at the best price: that may be far.
    if (key < at - le::kPennyTick) at = key + le::kPennyTick, level = side.next_worse(at);
    while (level && at > key) level = side.next_worse(at);
    return level && at == key ? level->qty : 0;
}

// All levels of one side, best to worst, as two arrays. That is faster to
// compare than walking two ladders in step.
class FlatSide {
public:
    void read(const le::SideLadder& side) {
        const std::size_t most = le::SideLadder::kWindow + side.cold_levels();
        if (keys_.size() < most) keys_.resize(most), shares_.resize(most);
        levels_ = 0;
        side.for_each([&](std::int32_t key, const le::Level& level) {
            keys_[levels_] = key, shares_[levels_] = level.qty;
            ++levels_;
            return true;
        });
    }
    std::size_t levels() const noexcept { return levels_; }
    bool operator==(const FlatSide& o) const noexcept {
        return levels_ == o.levels_ &&
               (levels_ == 0 ||
                (std::memcmp(keys_.data(), o.keys_.data(), levels_ * sizeof(keys_[0])) == 0 &&
                 std::memcmp(shares_.data(), o.shares_.data(), levels_ * sizeof(shares_[0])) == 0));
    }

private:
    std::vector<std::int32_t> keys_;
    std::vector<std::uint64_t> shares_;
    std::size_t levels_ = 0;
};
// The same orders in the same queues.
inline bool same_orders(const le::MarketBook& a, const le::SideLadder& x, const le::MarketBook& b,
                        const le::SideLadder& y) {
    std::vector<std::tuple<std::int32_t, OrderId, le::Qty>> left, right;
    const auto list = [](const le::MarketBook& m, const le::SideLadder& side, auto& out) {
        side.for_each([&](std::int32_t key, const le::Level& level) {
            for (le::OrderIdx i = level.head; i != le::kNil; i = m.pool()[i].next)
                out.emplace_back(key, m.pool()[i].id, m.pool()[i].qty);
            return true;
        });
    };
    list(a, x, left), list(b, y, right);
    return left == right;
}

struct VerifyReport {
    std::uint64_t messages = 0, events = 0, quotes = 0, trades = 0;
    std::uint64_t changes_compared = 0; // best prices, and every level that a message changed
    std::uint64_t sides_compared = 0;   // all levels of the side that a message changed
    std::uint64_t levels_compared = 0;  // in all of those together
    std::uint64_t books_compared = 0;   // both sides, down to every single order
};

// Reads the file and the database side by side. The file goes straight into
// LatencyEngine's book. The database's stocks are merged back into the order of
// the file by `seq`, and each has a book of its own, built from its rows alone.
//
// After every message, both books of that stock must have the same best prices
// and the same shares at each price that the message touched. A book cannot
// become different in any other place, so this covers all levels. To not only
// trust that argument, ALL levels of the changed side are compared after every
// `full_every`-th message (1: after every one, which takes about ten times
// longer), and every single order in every queue now and then.
//
// Quotes and trades must be the ones that those books produce.
// Throws at the first difference.
class DayVerifier {
public:
    static constexpr std::uint64_t kCompareOrdersEvery = 1'000'000;  // messages

    DayVerifier(const Database& db, const std::string& day, std::uint32_t max_orders,
                std::uint64_t full_every)
        : raw_(max_orders * 4), full_every_(full_every) {
        auto symbols = db.symbols(day);
        symbols.emplace_back(kMarketSymbol);
        for (const std::string& s : symbols) {
            stocks_.push_back(std::make_unique<Stock>(db, day, s, max_orders));
            const Stock& stock = *stocks_.back();
            if (!stock.events.done()) next_.push({stock.event().seq, stocks_.size() - 1});
        }
    }

    VerifyReport run(const std::uint8_t* data, std::size_t size) {
        ItchDecoder decoder([&](le::SymbolId s, const Event& e) { compare_event(s, e); },
                            [&](le::SymbolId s, const std::string& name) { names_[s] = name; });
        for (std::size_t at = 0; size - at >= 2;) {
            const std::size_t len = le::itch::load_be<std::uint16_t>(data + at);
            if (size - at < 2 + len) break;
            raw_.apply(data + at + 2, len);
            decoder.message(data + at + 2, len);
            if (++report_.messages % kCompareOrdersEvery == 0) compare_orders();
            at += 2 + len;
        }
        require(decoder.counts().bad == 0, "the file has messages we cannot read");
        require(next_.empty(), "the database has events that the file does not");
        for (const auto& s : stocks_)
            require(s->quotes.done() && s->trades.done(), "left over quotes or trades");
        compare_orders();
        return report_;
    }

private:
    struct Stock {
        Stock(const Database& db, const std::string& day, std::string symbol, std::uint32_t orders)
            : name(std::move(symbol)),
              events(db.table(day, name, "events")),
              quotes(db.table(day, name, "quotes")),
              trades(db.table(day, name, "trades")),
              book(orders) {}
        Event event() const { return event_at(events.columns(), events.row()); }
        std::string name;
        TableCursor events, quotes, trades;
        BookBuilder book;
        le::SymbolId locate = 0;  // what the file calls it
    };

    void compare_event(le::SymbolId locate, const Event& want) {
        ++report_.events;
        require(!next_.empty(), "the database has fewer events than the file");
        const std::size_t index = next_.top().second;
        Stock& s = *stocks_[index];
        next_.pop();
        require(s.name == (locate == 0 ? std::string(kMarketSymbol) : names_[locate]),
                "an event of another stock");
        s.locate = locate;
        const Event got = s.event();
        require(got == want, "an event is not the same");
        s.events.next();
        if (!s.events.done()) {
            const std::uint64_t seq = s.event().seq;
            require(seq > got.seq, "rows are out of order");
            next_.push({seq, index});
        }
        if (locate == 0) return;
        // The order has to be looked up before the event takes it away.
        const le::OrderNode* old = s.book.market().order(got.order_id);
        const bool is_add = got.type == EventType::Add;
        const bool changes_book = is_add || old != nullptr;
        const Side side = is_add ? static_cast<Side>(got.side) : old ? old->side : Side::Buy;
        const Price old_price = old ? old->price : got.price;
        s.book.apply(got, [&](const Quote& q) { compare_row(s.quotes, q, quote_at), ++report_.quotes; },
                     [&](const Trade& t) { compare_row(s.trades, t, trade_at), ++report_.trades; });
        require(raw_.bbo(locate) == s.book.bbo(), "best prices differ");
        require(raw_.trading(locate) == s.book.trading(), "trading states differ");
        if (!changes_book) return;
        const le::Book *a = raw_.book(locate), *b = s.book.book();
        require(a && b, "a book is missing");
        for (const Price price : {old_price, got.price}) {
            const std::int32_t key = le::price_to_key(side, price);
            require(shares_at(a->side(side), key) == shares_at(b->side(side), key),
                    "the shares at a price differ");
        }
        if (++report_.changes_compared % full_every_ != 0) return;
        left_.read(a->side(side)), right_.read(b->side(side));
        require(left_ == right_, "price levels differ");
        ++report_.sides_compared;
        report_.levels_compared += left_.levels();
    }
    template <class Row, class At>
    void compare_row(TableCursor& c, const Row& want, At&& at) {
        require(!c.done() && at(c.columns(), c.row()) == want, "a quote or trade is not the same");
        c.next();
    }
    void compare_orders() {
        for (const auto& s : stocks_) {
            const le::Book *a = raw_.book(s->locate), *b = s->book.book();
            if (s->locate == 0 || !a || !b) continue;
            for (int side = 0; side < 2; ++side)
                require(same_orders(raw_, a->sides[side], s->book.market(), b->sides[side]),
                        "orders in a queue differ");
            ++report_.books_compared;
        }
    }
    void require(bool ok, const char* what) const {
        if (!ok)
            throw std::runtime_error(std::string("not the same day: ") + what + ", at message " +
                                     std::to_string(report_.messages));
    }

    le::MarketBook raw_;
    std::vector<std::unique_ptr<Stock>> stocks_;
    using Next = std::pair<std::uint64_t, std::size_t>;  // seq, stock
    std::priority_queue<Next, std::vector<Next>, std::greater<>> next_;
    std::map<le::SymbolId, std::string> names_;
    std::uint64_t full_every_;
    FlatSide left_, right_;
    VerifyReport report_;
};

}  // namespace qb
