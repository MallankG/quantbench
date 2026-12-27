#pragma once
// Rebuilds one stock's book from Events and reports quotes and trades.
#include "le/book/market_book.hpp"
#include "qb/common/event.hpp"

namespace qb {

class BookBuilder {
public:
    static constexpr le::SymbolId kSymbol = 1;  // one stock per builder

    explicit BookBuilder(std::uint32_t max_orders = 1U << 20) : book_(max_orders) {}

    // on_trade(const Trade&) is called BEFORE the book changes, so it sees the
    // market that the trade happened in. on_quote(const Quote&) after it.
    template <class OnQuote, class OnTrade>
    void apply(const Event& e, OnQuote&& on_quote, OnTrade&& on_trade) {
        Trade t{e.seq, e.ts, e.qty, e.price, 0, TradeKind::Visible, 0};
        const auto q = static_cast<le::Qty>(e.qty);
        switch (e.type) {
            case EventType::Add:
                book_.on_add(kSymbol, e.order_id, e.side == 0 ? Side::Buy : Side::Sell, q, e.price, e.ts);
                break;
            case EventType::Execute:
            case EventType::ExecuteAt:
                if (const le::OrderNode* o = book_.order(e.order_id)) {
                    // The resting order is on one side, so the other side started it.
                    t.aggressor = o->side == Side::Buy ? -1 : 1;
                    if (e.type == EventType::Execute) t.price = o->price;
                    // Not printable: the auction's total already counts these shares.
                    if (e.type == EventType::Execute || e.flag) on_trade(static_cast<const Trade&>(t));
                }
                book_.on_execute(e.order_id, q, e.ts);
                break;
            case EventType::Cancel: book_.on_cancel(e.order_id, q, e.ts); break;
            case EventType::Delete: book_.on_delete(e.order_id, e.ts); break;
            case EventType::Replace: book_.on_replace(e.order_id, e.aux, q, e.price, e.ts); break;
            case EventType::Hidden:
                t.kind = TradeKind::Hidden;
                on_trade(static_cast<const Trade&>(t));
                return;
            case EventType::Cross:
                t.kind = TradeKind::Cross;
                t.cross = e.code;
                if (t.qty != 0) on_trade(static_cast<const Trade&>(t));
                return;
            case EventType::Action: book_.on_trading_action(kSymbol, e.code, e.ts); return;
            case EventType::System: book_.on_system(e.code, e.ts); return;
        }
        const le::Bbo now = book_.bbo(kSymbol);
        if (now == last_) return;
        last_ = now;
        on_quote(Quote{e.seq, e.ts, now.bid, now.ask, now.bid_qty, now.ask_qty});
    }
    void apply(const Event& e) {
        apply(e, [](const Quote&) {}, [](const Trade&) {});
    }

    const le::MarketBook& market() const noexcept { return book_; }
    const le::Book* book() const noexcept { return book_.book(kSymbol); }
    le::Bbo bbo() const noexcept { return book_.bbo(kSymbol); }
    bool trading() const noexcept { return book_.trading(kSymbol); }
    // True while nothing pointed at an unknown order or did not fit.
    bool clean() const noexcept {
        const auto& s = book_.stats();
        return s.unknown_order == 0 && s.inconsistent == 0 && s.capacity_drops == 0;
    }

private:
    le::MarketBook book_;
    le::Bbo last_;
};

}  // namespace qb
