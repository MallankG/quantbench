#pragma once
// Walks one raw day and rebuilds the book of each wanted stock along the way.
#include <algorithm>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "qb/ingest/book_builder.hpp"
#include "qb/ingest/itch_reader.hpp"

namespace qb {

struct StockBook {
    std::string symbol;
    std::size_t index = 0;  // 0, 1, 2... in the order of the day's stock list
    BookBuilder book{1U << 18};
};

// Calls on_trade(StockBook&, const Trade&) before, and on_event(StockBook&,
// const Event&) after each event of a wanted stock. No names = every stock.
// Throws when the day does not make sense, because half a day is worse than none.
template <class OnTrade, class OnEvent>
std::vector<std::unique_ptr<StockBook>> walk_day(const std::uint8_t* data, std::size_t size,
                                                 const std::vector<std::string>& symbols,
                                                 OnTrade&& on_trade, OnEvent&& on_event) {
    std::vector<std::unique_ptr<StockBook>> stocks;
    std::vector<StockBook*> by_locate(65536, nullptr);
    ItchDecoder decoder(
        [&](le::SymbolId s, const Event& e) {
            StockBook* stock = by_locate[s];
            if (!stock) return;
            stock->book.apply(e, [](const Quote&) {}, [&](const Trade& t) { on_trade(*stock, t); });
            on_event(*stock, e);
        },
        [&](le::SymbolId s, const std::string& name) {
            const bool wanted =
                symbols.empty() || std::find(symbols.begin(), symbols.end(), name) != symbols.end();
            if (!wanted || by_locate[s]) return;
            stocks.push_back(std::make_unique<StockBook>());
            stocks.back()->symbol = name;
            stocks.back()->index = stocks.size() - 1;
            by_locate[s] = stocks.back().get();
        });
    const std::size_t used = decoder.buffer(data, size);
    if (used != size || decoder.counts().bad != 0)
        throw std::runtime_error("this is not a whole ITCH 5.0 day");
    for (const std::string& name : symbols)
        if (std::none_of(stocks.begin(), stocks.end(),
                         [&](const auto& s) { return s->symbol == name; }))
            throw std::runtime_error("no stock " + name + " in this day");
    for (const auto& s : stocks)
        if (!s->book.clean()) throw std::runtime_error("the book of " + s->symbol + " went wrong");
    return stocks;
}

}  // namespace qb
