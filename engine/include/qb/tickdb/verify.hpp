#pragma once
// Proves that a day in the database is the day in Nasdaq's file.
#include <queue>
#include <stdexcept>
#include <string>

#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/database.hpp"

namespace qb {

// Same prices and same shares at every level of one side, best to worst.
inline bool same_levels(const le::SideLadder& a, const le::SideLadder& b) {
    if (a.empty() != b.empty()) return false;
    if (a.empty()) return true;
    std::int32_t key = b.best_key();
    const le::Level* other = &b.best_level();
    bool same = true;
    a.for_each([&](std::int32_t k, const le::Level& level) {
        same = other && key == k && other->qty == level.qty;
        if (same) other = b.next_worse(key);
        return same;
    });
    return same && other == nullptr;
}
// The same, and at every level the same orders in the same queue.
inline bool same_orders(const le::MarketBook& a, const le::SideLadder& x, const le::MarketBook& b,
                        const le::SideLadder& y) {
    if (!same_levels(x, y)) return false;
    std::vector<std::pair<OrderId, le::Qty>> left, right;
    const auto list = [](const le::MarketBook& m, const le::SideLadder& side, auto& out) {
        side.for_each([&](std::int32_t, const le::Level& level) {
            for (le::OrderIdx i = level.head; i != le::kNil; i = m.pool()[i].next)
                out.push_back({m.pool()[i].id, m.pool()[i].qty});
            return true;
        });
    };
    list(a, x, left), list(b, y, right);
    return left == right;
}

struct VerifyReport {
    std::uint64_t messages = 0, events = 0, quotes = 0, trades = 0;
    std::uint64_t books_compared = 0;   // all levels of both sides
    std::uint64_t queues_compared = 0;  // and every single order in them
};

// Reads the file and the database side by side. The file goes straight into
// LatencyEngine's book. The database's stocks are merged back into the order of
// the file by `seq`, and each has a book of its own, built from its rows alone.
// After every message both books of that stock must agree at every level.
// Quotes and trades must be the ones that those books produce.
// Throws at the first difference.
class DayVerifier {
public:
    static constexpr std::uint64_t kCompareQueuesEvery = 1'000'000;  // messages

    DayVerifier(const Database& db, std::string day, std::uint32_t max_orders)
        : raw_(max_orders * 4) {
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
            if (++report_.messages % kCompareQueuesEvery == 0) compare_queues();
            at += 2 + len;
        }
        require(decoder.counts().bad == 0, "the file has messages we cannot read");
        require(next_.empty(), "the database has events that the file does not");
        for (const auto& s : stocks_)
            require(s->quotes.done() && s->trades.done(), "left over quotes or trades");
        compare_queues();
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
        s.book.apply(got, [&](const Quote& q) { compare_row(s.quotes, q, quote_at), ++report_.quotes; },
                     [&](const Trade& t) { compare_row(s.trades, t, trade_at), ++report_.trades; });
        require(raw_.bbo(locate) == s.book.bbo(), "best prices differ");
        require(raw_.trading(locate) == s.book.trading(), "trading states differ");
        const le::Book *a = raw_.book(locate), *b = s.book.book();
        require((a == nullptr) == (b == nullptr), "one book is missing");
        if (!a) return;
        require(same_levels(a->sides[0], b->sides[0]) && same_levels(a->sides[1], b->sides[1]),
                "price levels differ");
        ++report_.books_compared;
    }
    template <class Row, class At>
    void compare_row(TableCursor& c, const Row& want, At&& at) {
        require(!c.done() && at(c.columns(), c.row()) == want, "a quote or trade is not the same");
        c.next();
    }
    void compare_queues() {
        for (const auto& s : stocks_) {
            const le::Book *a = raw_.book(s->locate), *b = s->book.book();
            if (s->locate == 0 || !a || !b) continue;
            for (int side = 0; side < 2; ++side)
                require(same_orders(raw_, a->sides[side], s->book.market(), b->sides[side]),
                        "orders in a queue differ");
            ++report_.queues_compared;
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
    VerifyReport report_;
};

}  // namespace qb
