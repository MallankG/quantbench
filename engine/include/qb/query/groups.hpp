#pragma once
// Adding up: one Tally per group and per function, small enough to have many.
#include <bit>

#include "qb/query/block_reader.hpp"
#include "qb/query/result.hpp"

namespace qb::query {

// What a function has seen so far. Whole numbers are added exactly, in 128
// bits, so the answer does not depend on the order. Fractions are added per
// block, and the blocks are then combined in order, whatever thread did them.
struct Tally {
    std::uint64_t n = 0;  // values that were there
    Int128 sum = 0;       // sum, avg; vwap: price x qty; twavg: value x ns
    Int128 weight = 0;    // vwap: shares; twavg: ns
    double real = 0;  // the same as `sum`, for fractions. stddev: squared distance from the mean
    double mean = 0;  // stddev
    std::int64_t value = 0;  // min, max, first, last. Fractions: the bits of the double
    std::int64_t at = 0;     // first, last: seq or row number, to compare with others
    std::uint32_t day = 0;   // ... which only count within one day
};

inline std::int64_t bits(double d) noexcept { return std::bit_cast<std::int64_t>(d); }
inline double real(std::int64_t b) noexcept { return std::bit_cast<double>(b); }

// Mean and squared distance of two lists together (Chan, Golub and LeVeque, 1979).
inline void add_spread(Tally& t, std::uint64_t n, double mean, double squares) noexcept {
    if (n == 0) return;
    const double before = static_cast<double>(t.n), more = static_cast<double>(n),
                 all = before + more;
    const double gap = mean - t.mean;
    t.real += squares + gap * gap * before * more / all;
    t.mean += gap * more / all;
    t.n += n;
}

// `b` comes later in the day than `a`, or is another stock on the same day.
inline void merge(Fn fn, bool is_real, Tally& a, const Tally& b) noexcept {
    if (fn == Fn::Stddev) return add_spread(a, b.n, b.mean, b.real);
    if (b.n > 0 && (fn == Fn::Min || fn == Fn::Max)) {
        const bool less = is_real ? real(b.value) < real(a.value) : b.value < a.value;
        const bool more = is_real ? real(b.value) > real(a.value) : b.value > a.value;
        if (a.n == 0 || (fn == Fn::Min ? less : more)) a.value = b.value;
    }
    if (b.n > 0 && (fn == Fn::First || fn == Fn::Last)) {
        const bool before = b.day != a.day ? b.day < a.day : b.at < a.at;
        if (a.n == 0 || (fn == Fn::First) == before) a.value = b.value, a.at = b.at, a.day = b.day;
    }
    a.n += b.n, a.sum += b.sum, a.weight += b.weight, a.real += b.real;
}

// The finished number. Money becomes dollars here and nowhere earlier.
inline Cell finish(const Select& s, const Tally& t) {
    const ColumnDef* d = s.column.def;
    const long double scale = static_cast<long double>(s.fn == Fn::Vwap ? kDollar
                                                       : d              ? d->scale
                                                                        : 1);
    const bool fraction = d && d->kind == Kind::Real;
    const auto out = [](long double v) { return Cell{static_cast<double>(v)}; };
    if (s.fn == Fn::Count) return static_cast<std::int64_t>(t.n);
    if (s.fn == Fn::Vwap || (s.fn == Fn::Twavg && !fraction))
        return t.weight == 0 ? Cell{}
                             : out(static_cast<long double>(t.sum) /
                                   (static_cast<long double>(t.weight) * scale));
    if (s.fn == Fn::Twavg)
        return t.weight == 0 ? Cell{} : out(t.real / static_cast<long double>(t.weight));
    if (t.n == 0) return {};
    const auto n = static_cast<long double>(t.n);
    switch (s.fn) {
        case Fn::Sum:
            if (fraction) return t.real;
            if (d->kind == Kind::Money) return out(static_cast<long double>(t.sum) / scale);
            if (t.sum > std::numeric_limits<std::int64_t>::max())
                throw Refusal("too_large", "The sum does not fit in 64 bits.");
            return static_cast<std::int64_t>(t.sum);
        case Fn::Avg:
            return out(
                (fraction ? static_cast<long double>(t.real) : static_cast<long double>(t.sum)) /
                (n * scale));
        case Fn::Stddev:  // of a sample, so n - 1; one value has none
            return t.n < 2 ? Cell{}
                           : out(std::sqrt(static_cast<long double>(t.real) / (n - 1)) / scale);
        default: break;
    }
    if (fraction) return real(t.value);
    if (d->kind == Kind::Money) return out(static_cast<long double>(t.value) / scale);
    if (d->kind == Kind::Choice) return choice_name(*d, t.value);
    return t.value;
}

// The groups that one block of rows produced, in time order.
struct GroupList {
    struct Key {
        std::int64_t bucket = 0;
        std::uint32_t code = 0;  // the group_by columns, folded into one number
    };
    std::vector<Key> keys;
    std::vector<Tally> tallies;  // functions() for each key
};

[[noreturn]] inline void refuse_groups() {
    throw Refusal("too_many_groups",
                  "This question makes too many groups. Use a wider bucket, or ask about less time.");
}

// The groups that are open at one moment: all of one time bucket. Rows come in
// time order, so when the bucket changes, the old groups are complete (for this
// block) and move to the list. No hash table is needed.
class OpenGroups {
public:
    // `most`: tallies that this block may put on its list. One quote can last for hours,
    // so a single row can already make millions of groups.
    void start(std::uint32_t codes, std::size_t functions, std::uint64_t most, GroupList& out) {
        functions_ = functions, most_ = most, out_ = &out;
        used_.assign(codes, 0);
        tallies_.assign(codes * functions, Tally{});
        touched_.clear();
        bucket_ = 0;
    }
    void move_to(std::int64_t bucket) {
        if (bucket == bucket_) return;
        close();
        bucket_ = bucket;
    }
    void touch(std::uint32_t code) {
        if (used_[code]) return;
        used_[code] = 1;
        touched_.push_back(code);
    }
    Tally* tallies(std::uint32_t code) noexcept { return &tallies_[code * functions_]; }
    void close() {
        if (out_->tallies.size() + touched_.size() * functions_ > most_) refuse_groups();
        std::sort(touched_.begin(), touched_.end());
        for (const std::uint32_t code : touched_) {
            Tally* t = tallies(code);
            out_->keys.push_back({bucket_, code});
            out_->tallies.insert(out_->tallies.end(), t, t + functions_);
            std::fill_n(t, functions_, Tally{});
            used_[code] = 0;
        }
        touched_.clear();
    }

private:
    std::size_t functions_ = 0;
    std::uint64_t most_ = 0;
    std::int64_t bucket_ = 0;
    std::vector<std::uint8_t> used_;
    std::vector<std::uint32_t> touched_;
    std::vector<Tally> tallies_;
    GroupList* out_ = nullptr;
};

}  // namespace qb::query
