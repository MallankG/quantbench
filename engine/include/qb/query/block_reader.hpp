#pragma once
// Hands out one block of a table as batches of columns. Nothing is decoded or
// computed before somebody asks for it.
#include <bit>
#include <memory>
#include <new>

#include "qb/query/kernels.hpp"

namespace qb::query {

inline constexpr std::uint32_t kReadRows = 65'536 + 64;  // the most that decode() writes

class Buffer {  // memory that is made when first used and then kept
public:
    std::int64_t* get(std::size_t n) {
        if (n > size_) {
            data_.reset(new (std::align_val_t{64}) std::int64_t[n]());
            size_ = n;
        }
        return data_.get();
    }

private:
    struct Free {
        void operator()(std::int64_t* p) const noexcept {
            ::operator delete[](p, std::align_val_t{64});
        }
    };
    std::unique_ptr<std::int64_t[], Free> data_;
    std::size_t size_ = 0;
};
inline constexpr std::size_t kRawColumns = 10;  // the widest table
inline constexpr std::size_t kAllColumns = 16;  // with the computed ones, rounded up
struct ReadBuffers {
    Buffer raw[kRawColumns], quote_raw[kRawColumns];        // whole blocks
    Buffer joined[kRawColumns], computed[2 * kAllColumns];  // one batch each
};

// One column of one batch. Exactly one of `i` and `d` is set. With `missing`,
// some values may be kMissing (or NaN), and somebody has to look.
struct Values {
    const std::int64_t* i = nullptr;
    const double* d = nullptr;
    bool missing = false;
};
// What the block statistics promise about a column. `complete`: nothing is missing.
struct Bounds {
    std::int64_t lo = kMissing, hi = std::numeric_limits<std::int64_t>::max();
    bool complete = false;
};

inline std::size_t place_of(const TableDef& t, const ColumnDef* def) noexcept {
    return static_cast<std::size_t>(def - t.columns.data());
}
namespace quote_at {  // places in kQuoteColumns, checked below
inline constexpr std::size_t bid = 2, ask = 3, bid_qty = 4, ask_qty = 5;
static_assert(kQuoteColumns[bid].name == "bid" && kQuoteColumns[ask].name == "ask" &&
              kQuoteColumns[bid_qty].name == "bid_qty" && kQuoteColumns[ask_qty].name == "ask_qty");
}  // namespace quote_at
namespace trade_at {
inline constexpr std::size_t qty = 2, price = 3;
static_assert(kTradeColumns[qty].name == "qty" && kTradeColumns[price].name == "price");
}  // namespace trade_at
inline constexpr std::size_t kSeq = 0, kTs = 1;  // in every table

template <class Table>
class BlockReader {
public:
    // `quotes` is only needed for the as-of join.
    BlockReader(ReadBuffers& buffers, const TableDef& def, const Table& table, const Table* quotes)
        : buffers_(buffers), def_(def), table_(table), quotes_(quotes) {
        for (const ColumnDef& c : def_.columns)
            if (c.formula == Formula::None) index_[place_of(def_, &c)] = column_in(table_, c.name);
        if (quotes_)
            for (const ColumnDef& c : kQuoteColumns)
                if (c.formula == Formula::None)
                    quote_index_[place_of(table_def(TableId::Quotes), &c)] =
                        column_in(*quotes_, c.name);
    }

    void open(std::size_t block) {
        block_ = block;
        decoded_ = 0;
        rows_ = table_.stats(index_[kTs], block).rows;
    }
    std::uint32_t rows() const noexcept { return rows_; }

    // A stored column of the whole block.
    const std::int64_t* raw(std::size_t place) {
        std::int64_t* out = buffers_.raw[place].get(kReadRows);
        if (!(decoded_ >> place & 1U)) {
            if (table_.decode(index_[place], block_, out) != rows_)
                throw std::runtime_error("a table block has the wrong number of rows");
            decoded_ |= 1U << place;
        }
        return out;
    }
    // Puts the start of the next block's first row behind the last time, so that
    // ts[i + 1] is right for every row.
    void set_end(std::int64_t ts) {
        raw(kTs);
        buffers_.raw[kTs].get(kReadRows)[rows_] = ts;
    }
    auto raw_stats(std::size_t place) const { return table_.stats(index_[place], block_); }

    // What the statistics say about any column of this table, without reading it.
    Bounds bounds(const ColumnDef& c) const {
        const auto of = [&](std::size_t place) {
            const auto s = raw_stats(place);
            return Bounds{s.min, s.max, !def_.columns[place].zero_is_missing || s.min > 0};
        };
        switch (c.formula) {
            case Formula::None: return of(place_of(def_, &c));
            case Formula::Spread: {
                const Bounds bid = of(quote_at::bid), ask = of(quote_at::ask);
                return {ask.lo - bid.hi, ask.hi - bid.lo, bid.complete && ask.complete};
            }
            case Formula::Mid: {
                const Bounds bid = of(quote_at::bid), ask = of(quote_at::ask);
                return {bid.lo + ask.lo, bid.hi + ask.hi, bid.complete && ask.complete};
            }
            case Formula::Notional: {
                const Bounds price = of(trade_at::price), qty = of(trade_at::qty);
                std::int64_t hi = 0;
                if (qty.lo < 0 || price.lo < 0 || __builtin_mul_overflow(price.hi, qty.hi, &hi))
                    throw Refusal("too_large", "price times qty does not fit in 64 bits.");
                return {price.lo * qty.lo, hi, price.complete};
            }
            case Formula::Imbalance: break;
        }
        return {};
    }

    // The next calls to values() are about rows start .. start + n - 1.
    void batch(std::uint32_t start, std::uint32_t n) noexcept {
        start_ = start, n_ = n;
        computed_ = 0;
    }
    Values values(const Column& c) {
        const TableDef& def = c.joined ? table_def(TableId::Quotes) : def_;
        const std::size_t place = place_of(def, c.def);
        const std::size_t slot = place + (c.joined ? kAllColumns : 0);
        if (!(computed_ >> slot & 1U)) {
            cache_[slot] = compute(c, place, buffers_.computed[slot]);
            computed_ |= 1U << slot;
        }
        return cache_[slot];
    }

    // As-of join: for each selected row of this batch, the latest quote whose
    // seq is smaller. A quote with the SAME seq was caused by the trade itself.
    // `wanted`: one bit per stored quote column. Both sides are sorted by seq,
    // so this only ever walks forward inside one block of rows.
    void join(const kernel::Selection& rows, std::uint32_t wanted) {
        const std::int64_t* seq = raw(kSeq) + start_;
        std::uint32_t first = 0;  // rows before this one already have their values
        for (std::uint32_t k = 0; k < rows.n; ++k) {
            const std::int64_t s = seq[rows[k]];
            if (!covers(s)) {
                gather(rows, first, k, wanted);
                first = k;
                seek(s);
            }
            if (quote_block_ != kNoBlock) advance(s);
            found_[k] = quote_row_;
        }
        gather(rows, first, rows.n, wanted);
    }

private:
    static constexpr std::size_t kNoBlock = ~std::size_t{0};

    static int column_in(const Table& t, std::string_view name) {
        const int c = t.column(name);
        if (c < 0) throw std::runtime_error("a table has no column " + std::string(name));
        return c;
    }

    Values compute(const Column& c, std::size_t place, Buffer& buffer) {
        // Stored columns: joined ones sit in batch buffers and may always miss.
        const auto stored = [&](std::size_t p) {
            return c.joined ? buffers_.joined[p].get(kBatch) : raw(p) + start_;
        };
        const auto complete = [&](std::size_t p) { return !c.joined && raw_stats(p).min > 0; };
        if (c.def->formula == Formula::None) {
            const std::int64_t* v = stored(place);
            if (!c.def->zero_is_missing || complete(place)) return {v, nullptr, c.joined};
            std::int64_t* out = buffer.get(kBatch);
            for (std::uint32_t i = 0; i < n_; ++i) out[i] = v[i] > 0 ? v[i] : kMissing;
            return {out, nullptr, true};
        }
        std::int64_t* out = buffer.get(kBatch);
        switch (c.def->formula) {
            case Formula::Spread:
            case Formula::Mid: {
                const std::int64_t *bid = stored(quote_at::bid), *ask = stored(quote_at::ask);
                const std::int64_t sign = c.def->formula == Formula::Mid ? 1 : -1;
                const bool all = complete(quote_at::bid) && complete(quote_at::ask);
                if (all)
                    for (std::uint32_t i = 0; i < n_; ++i)
                        out[i] = sign < 0 ? ask[i] - bid[i] : ask[i] + bid[i];
                else
                    for (std::uint32_t i = 0; i < n_; ++i)
                        out[i] = bid[i] <= 0 || ask[i] <= 0 ? kMissing
                                 : sign < 0                 ? ask[i] - bid[i]
                                                            : ask[i] + bid[i];
                return {out, nullptr, !all};
            }
            case Formula::Notional: {
                const std::int64_t *price = stored(trade_at::price), *qty = stored(trade_at::qty);
                const bool all = complete(trade_at::price);
                for (std::uint32_t i = 0; i < n_; ++i)
                    out[i] = price[i] > 0 ? price[i] * qty[i] : kMissing;
                return {out, nullptr, !all};
            }
            default: {  // Imbalance
                const std::int64_t *bid = stored(quote_at::bid_qty),
                                   *ask = stored(quote_at::ask_qty);
                auto* real = reinterpret_cast<double*>(out);
                for (std::uint32_t i = 0; i < n_; ++i)
                    real[i] = bid[i] < 0 || ask[i] < 0
                                  ? std::numeric_limits<double>::quiet_NaN()  // no quote was found
                                  : static_cast<double>(bid[i] - ask[i]) /
                                        static_cast<double>(bid[i] + ask[i]);
                return {nullptr, real, true};  // 0 / 0 is NaN too: an empty book leans nowhere
            }
        }
    }

    // --- the quote side of the join ---
    const std::int64_t* quote_raw(std::size_t place) {
        std::int64_t* out = buffers_.quote_raw[place].get(kReadRows);
        if (!(quote_decoded_ >> place & 1U)) {
            quotes_->decode(quote_index_[place], quote_block_, out);
            quote_decoded_ |= 1U << place;
        }
        return out;
    }
    std::int64_t first_seq(std::size_t block) const {
        return quotes_->stats(quote_index_[kSeq], block).min;
    }
    // Is the answer for `s` in the block that is open now?
    bool covers(std::int64_t s) const noexcept { return s >= covers_from_ && s <= covers_to_; }
    void seek(std::int64_t s) {
        std::size_t lo = 0, hi = quotes_->blocks();  // the first block that starts at s or later
        while (lo < hi) {
            const std::size_t middle = (lo + hi) / 2;
            first_seq(middle) < s ? lo = middle + 1 : hi = middle;
        }
        covers_to_ =
            lo < quotes_->blocks() ? first_seq(lo) : std::numeric_limits<std::int64_t>::max();
        quote_row_ = 0;
        quote_decoded_ = 0;
        if (lo == 0) {  // no quote yet
            quote_block_ = kNoBlock;
            covers_from_ = std::numeric_limits<std::int64_t>::min();
            return;
        }
        quote_block_ = lo - 1;
        covers_from_ = first_seq(quote_block_) + 1;  // the block's first quote is for later rows
        quote_rows_ = quotes_->stats(quote_index_[kSeq], quote_block_).rows;
    }
    // Moves quote_row_ to the last quote with seq < s: big steps first, then halves.
    // The quote at quote_row_ always has seq < s already: seek() found a block that
    // starts before s, and the rows of a unit come in seq order.
    void advance(std::int64_t s) {
        const std::int64_t* seq = quote_raw(kSeq);
        std::uint32_t step = 1, lo = quote_row_;
        while (lo + step < quote_rows_ && seq[lo + step] < s) lo += step, step *= 2;
        for (; step > 0; step /= 2)
            if (lo + step < quote_rows_ && seq[lo + step] < s) lo += step;
        quote_row_ = lo;
    }
    void gather(const kernel::Selection& rows, std::uint32_t begin, std::uint32_t end,
                std::uint32_t wanted) {
        if (begin == end) return;
        for (std::uint32_t left = wanted; left != 0; left &= left - 1) {
            const auto place = static_cast<std::size_t>(std::countr_zero(left));
            std::int64_t* out = buffers_.joined[place].get(kBatch);
            if (quote_block_ == kNoBlock) {
                for (std::uint32_t k = begin; k < end; ++k) out[rows[k]] = kMissing;
                continue;
            }
            const std::int64_t* from = quote_raw(place);
            for (std::uint32_t k = begin; k < end; ++k) out[rows[k]] = from[found_[k]];
        }
    }

    ReadBuffers& buffers_;
    const TableDef& def_;
    const Table& table_;
    const Table* quotes_;
    int index_[kAllColumns] = {}, quote_index_[kAllColumns] = {};
    std::size_t block_ = 0;
    std::uint32_t rows_ = 0, decoded_ = 0;
    std::uint32_t start_ = 0, n_ = 0, computed_ = 0;
    Values cache_[2 * kAllColumns];

    std::size_t quote_block_ = kNoBlock;
    std::int64_t covers_from_ = 1, covers_to_ = 0;  // nothing yet
    std::uint32_t quote_rows_ = 0, quote_row_ = 0, quote_decoded_ = 0;
    std::uint32_t found_[kBatch];
};

}  // namespace qb::query
