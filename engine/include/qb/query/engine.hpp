#pragma once
// Runs a plan. The work is cut into units of one block of one table; threads
// take units, and the results are put together in the order of the units, so
// the answer is the same for any number of threads.
//
// Inside a unit, 2,048 rows at a time go through the same steps: decode only
// the columns that are needed, compute, keep the rows that match, add up.
#include <chrono>
#include <unordered_map>

#include "qb/query/groups.hpp"
#include "qb/query/pool.hpp"

namespace qb::query {

struct RunOptions {
    unsigned threads = 1;
    Split split = Split::Steal;
    std::uint64_t max_rows_scanned = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t max_cells = 4'000'000;    // groups x functions, before blocks are combined
    std::chrono::milliseconds max_time{0};  // 0: no limit
};

namespace detail {

// Everything a thread needs to work, kept for its next query.
struct Scratch {
    ReadBuffers read;
    OpenGroups groups;
    std::uint32_t selected[kBatch + 4], some[kBatch], present[kBatch], codes[kBatch], sorted[kBatch];
    std::vector<std::uint32_t> rows_of;  // per code: how many rows of the run, then where its list ends
    std::vector<std::uint32_t> seen;     // the codes of the run
};
inline Scratch& scratch() {
    thread_local const std::unique_ptr<Scratch> mine = std::make_unique<Scratch>();
    return *mine;
}

template <class Db>
class Run {
    using Table = std::remove_cvref_t<decltype(std::declval<const Db&>().table("", "", ""))>;
    static constexpr std::uint32_t kNoRow = ~0U;

    struct Part {  // one stock on one day
        std::uint32_t day = 0, symbol = 0;
        const Table* table = nullptr;
        const Table* quotes = nullptr;  // for the as-of join
        int seq = 0, ts = 1;            // places of the columns in the file
    };
    struct Unit {
        std::uint32_t part = 0;
        std::uint32_t block = 0;
        std::uint32_t carry = kNoRow;  // twavg: the row whose quote is in force at `from`
    };
    struct Output {
        GroupList groups;
        std::vector<std::int64_t> cells;  // plain rows: one number per selected column
        std::uint64_t scanned = 0, matched = 0;
        bool read = false;
    };

public:
    Run(const Db& db, const Plan& plan, const RunOptions& options)
        : plan_(plan), options_(options), def_(table_def(plan.table)),
          deadline_(std::chrono::steady_clock::now() + options.max_time) {
        for (const Filter& f : plan_.where) (f.column.joined ? joined_filters_ : filters_).push_back(&f);
        const auto want = [&](const Column& c) {
            if (c.def && c.joined) wanted_ |= inputs(*c.def);
        };
        for (const Filter& f : plan_.where) want(f.column);
        for (const Select& s : plan_.select) want(s.column);
        for (const GroupKey& g : plan_.group_by) {
            if (g.by == GroupKey::By::Bucket) width_ = static_cast<std::int64_t>(g.width);
            if (g.by == GroupKey::By::Column) codes_ *= g.column.def->codes;
            by_symbol_ |= g.by == GroupKey::By::Symbol;
        }
        weighs_time_ = plan_.uses(Fn::Twavg);
        find_parts(db);
        find_units();
    }

    Result operator()(Pool& pool) {
        Result r;
        r.columns = output_columns(plan_);
        r.notes = notes_;
        outputs_.resize(units_.size());
        r.stats.threads = pool.run(options_.threads, units_.size(), [&](std::size_t u) { work(u); }, options_.split);
        for (const Output& o : outputs_) {
            r.stats.rows_scanned += o.scanned, r.stats.rows_matched += o.matched;
            r.stats.blocks_read += o.read;
        }
        r.stats.blocks_skipped = blocks_ - r.stats.blocks_read;
        plan_.rows() ? collect_rows(r) : collect_groups(r);
        return r;
    }

private:
    // --- before the threads start ---

    static std::uint32_t inputs(const ColumnDef& c) {  // stored quote columns behind one column, as bits
        switch (c.formula) {
            case Formula::Spread:
            case Formula::Mid: return 1U << quote_at::bid | 1U << quote_at::ask;
            case Formula::Imbalance: return 1U << quote_at::bid_qty | 1U << quote_at::ask_qty;
            default: return 1U << place_of(table_def(TableId::Quotes), &c);
        }
    }

    void find_parts(const Db& db) {
        for (std::uint32_t d = 0; d < plan_.days.size(); ++d) {
            const std::vector<std::string> here = db.symbols(plan_.days[d]);
            for (std::uint32_t s = 0; s < plan_.symbols.size(); ++s) {
                const std::string &day = plan_.days[d], &symbol = plan_.symbols[s];
                if (std::find(here.begin(), here.end(), symbol) == here.end()) {
                    notes_.push_back("There is no " + symbol + " on " + day + ".");
                    continue;
                }
                Part p{d, s, &db.table(day, symbol, def_.name), nullptr, 0, 1};
                if (wanted_ != 0) p.quotes = &db.table(day, symbol, "quotes");
                p.seq = p.table->column("seq"), p.ts = p.table->column("ts");
                if (p.seq < 0 || p.ts < 0) throw std::runtime_error("a table has no seq or no ts");
                parts_.push_back(p);
            }
        }
    }

    // Blocks that can hold a matching row, from the statistics alone.
    void find_units() {
        std::uint64_t rows = 0;
        bool outside = false;
        const auto from = static_cast<std::int64_t>(plan_.from), to = static_cast<std::int64_t>(plan_.to);
        for (std::uint32_t p = 0; p < parts_.size(); ++p) {
            const Table& t = *parts_[p].table;
            blocks_ += t.blocks();
            Unit carry;
            if (weighs_time_) carry = find_carry(p);
            BlockReader<Table> reader(scratch().read, def_, t, nullptr);
            for (std::uint32_t b = 0; b < t.blocks(); ++b) {
                const auto ts = t.stats(parts_[p].ts, b);
                const bool carries = carry.carry != kNoRow && carry.block == b;
                if (!carries && (ts.max < from || ts.min >= to)) continue;
                outside |= std::max(ts.min, from) < kSessionOpen || std::min(ts.max, to - 1) >= kSessionClose;
                reader.open(b);
                if (!std::all_of(filters_.begin(), filters_.end(),
                                 [&](const Filter* f) { return can_match(reader.bounds(*f->column.def), f->test); }))
                    continue;
                units_.push_back({p, b, carries ? carry.carry : kNoRow});
                rows += ts.rows;
            }
        }
        if (outside) notes_.push_back("This includes time outside the regular session, 09:30 to 16:00.");
        if (rows > options_.max_rows_scanned)
            throw Refusal("too_much_work", "This question reads " + std::to_string(rows) + " rows; the limit is " +
                                               std::to_string(options_.max_rows_scanned) +
                                               ". Ask about less time, fewer stocks or fewer days.");
    }
    // The last quote before `from` is still in force at `from`.
    Unit find_carry(std::uint32_t part) const {
        const Table& t = *parts_[part].table;
        const auto from = static_cast<std::int64_t>(plan_.from);
        std::uint32_t b = 0;
        while (b < t.blocks() && t.stats(parts_[part].ts, b).min < from) ++b;
        if (b == 0) return {};
        std::int64_t* ts = scratch().read.raw[kTs].get(kReadRows);
        const std::uint32_t n = t.decode(parts_[part].ts, --b, ts);
        return {part, b, static_cast<std::uint32_t>(std::lower_bound(ts, ts + n, from) - ts) - 1};
    }
    static bool can_match(const Bounds& b, const Test& t) {
        if (t.is == Test::Is::Range) return b.lo <= t.hi && b.hi >= t.lo;
        if (t.is == Test::Is::NotEqual) return !(b.lo == t.lo && b.hi == t.lo);
        const auto first = std::lower_bound(t.set.begin(), t.set.end(), b.lo);
        return first != t.set.end() && *first <= b.hi;
    }
    static bool always_matches(const Bounds& b, const Test& t) {
        return t.is == Test::Is::Range && b.complete && b.lo >= t.lo && b.hi <= t.hi;
    }

    // --- one unit, on any thread ---

    void work(std::size_t u) {
        if (u > last_unit_.load(std::memory_order_relaxed)) return;  // enough rows without this one
        if (options_.max_time.count() > 0 && std::chrono::steady_clock::now() > deadline_)
            throw Refusal("too_much_work", "This question took longer than " +
                                               std::to_string(options_.max_time.count()) +
                                               " ms. Ask about less time, fewer stocks or fewer days.");
        const Unit& unit = units_[u];
        const Part& part = parts_[unit.part];
        Output& out = outputs_[u];
        Scratch& s = scratch();
        BlockReader<Table> reader(s.read, def_, *part.table, part.quotes);
        reader.open(unit.block);
        out.read = true;

        std::uint32_t begin = 0, end = reader.rows();
        const auto from = static_cast<std::int64_t>(plan_.from), to = static_cast<std::int64_t>(plan_.to);
        const auto time = reader.raw_stats(kTs);
        const auto first_at = [&](std::int64_t t) {
            const std::int64_t* ts = reader.raw(kTs);
            return static_cast<std::uint32_t>(std::lower_bound(ts, ts + reader.rows(), t) - ts);
        };
        if (time.min < from) begin = first_at(from);
        if (time.max >= to) end = first_at(to);
        out.scanned = end - begin;
        if (weighs_time_) {  // a quote ends where the next one starts, which may be in the next block
            const bool last = unit.block + 1 == part.table->blocks();
            reader.set_end(last ? to : part.table->stats(part.ts, unit.block + 1).min);
        }

        std::vector<const Filter*> tests;
        for (const Filter* f : filters_)
            if (!always_matches(reader.bounds(*f->column.def), f->test)) tests.push_back(f);
        check_bounds(reader);
        const bool rows = plan_.rows();
        if (!rows) s.groups.start(codes_, plan_.select.size(), out.groups);
        if (unit.carry != kNoRow) {
            reader.batch(unit.carry, 1);
            if (const auto keep = select(reader, s, 1, tests); keep.n > 0) add_time(reader, s, keep, unit.carry);
        }
        for (std::uint32_t at = begin; at < end; at += kBatch) {
            const std::uint32_t n = std::min(kBatch, end - at);
            reader.batch(at, n);
            const kernel::Selection keep = select(reader, s, n, tests);
            if (keep.n == 0) continue;
            out.matched += keep.n;
            if (!rows) {
                add_groups(reader, s, part, unit, keep, at);
            } else {
                add_rows(reader, part, keep, out.cells);
                if (plan_.order_by.empty() && out.cells.size() >= plan_.limit * plan_.select.size()) break;
                if (out.cells.size() > (4 * plan_.limit + 4096) * plan_.select.size()) keep_best(out.cells);
            }
        }
        if (!rows) {
            s.groups.close();
            if (cells_.fetch_add(out.groups.tallies.size(), std::memory_order_relaxed) + out.groups.tallies.size() > options_.max_cells)
                throw Refusal("too_many_groups", "This question makes too many groups. Use a wider bucket, or ask about less time.");
        } else if (plan_.order_by.empty()) {
            count_rows(u);
        } else {
            keep_best(out.cells);
        }
    }

    // Which rows of the batch pass every condition.
    kernel::Selection select(BlockReader<Table>& reader, Scratch& s, std::uint32_t n,
                             const std::vector<const Filter*>& tests) const {
        kernel::Selection keep{nullptr, n};
        const auto apply = [&](const Filter* f) {
            const Values v = reader.values(f->column);
            const Test& t = f->test;
            if (v.d) {
                keep.n = kernel::keep_if(keep, s.selected, [&](std::uint32_t i) { return t.pass_real(v.d[i]); });
            } else if (t.is == Test::Is::Range) {
                keep.n = keep.at ? kernel::keep_if(keep, s.selected,
                                                   [&](std::uint32_t i) {
                                                       return static_cast<unsigned>(v.i[i] >= t.lo) &
                                                              static_cast<unsigned>(v.i[i] <= t.hi);
                                                   })
                                 : kernel::select_range(v.i, n, t.lo, t.hi, s.selected);
            } else {
                keep.n = kernel::keep_if(keep, s.selected, [&](std::uint32_t i) { return t.pass(v.i[i]); });
            }
            keep.at = s.selected;
            return keep.n > 0;
        };
        for (const Filter* f : tests)
            if (!apply(f)) return keep;
        if (wanted_ != 0) reader.join(keep, wanted_);
        for (const Filter* f : joined_filters_)
            if (!apply(f)) return keep;
        if (keep.n == n) keep.at = nullptr;  // everything passed: the loops without a list are faster
        return keep;
    }

    // Numbers that the statistics say could overflow or leave their range are
    // refused before they are used. In real data this never happens.
    void check_bounds(const BlockReader<Table>& reader) const {
        for (const GroupKey& g : plan_.group_by)
            if (g.by == GroupKey::By::Column) {
                const ColumnDef& c = *g.column.def;
                const Bounds b = reader.bounds(c);
                if (b.lo < c.first_code || b.hi >= c.first_code + c.codes)
                    throw std::runtime_error("the column " + std::string(c.name) + " holds a value outside its list");
            }
        for (const Select& s : plan_.select) {
            const ColumnDef* c = s.column.def;
            if (!c || s.column.joined || c->kind == Kind::Symbol || c->kind == Kind::Day) continue;
            const Bounds b = reader.bounds(*c);  // refuses a notional that does not fit
            if (s.fn == Fn::Stddev && c->kind != Kind::Real && b.hi / 2 - b.lo / 2 > std::int64_t{1} << 54)
                throw Refusal("too_large", "stddev: the numbers are too far apart.");
        }
    }

    void add_groups(BlockReader<Table>& reader, Scratch& s, const Part& part, const Unit& unit,
                    const kernel::Selection& keep, std::uint32_t at) {
        if (codes_ > 1) fold_codes(reader, keep, s.codes);
        if (width_ == 0) return add_run(reader, s, part, unit, keep, at, 0);
        const std::int64_t* ts = reader.raw(kTs) + at;
        for (std::uint32_t k = 0; k < keep.n;) {  // rows are in time order: cut where the bucket changes
            const std::int64_t bucket = ts[keep[k]] / width_, end = (bucket + 1) * width_;
            std::uint32_t next = keep.n;
            if (ts[keep[keep.n - 1]] >= end) {
                std::uint32_t lo = k, step = 1;  // lo is inside; steps double, then halve
                while (lo + step < keep.n && ts[keep[lo + step]] < end) lo += step, step *= 2;
                for (; step > 0; step /= 2)
                    if (lo + step < keep.n && ts[keep[lo + step]] < end) lo += step;
                next = lo + 1;
            }
            kernel::Selection run{keep.at ? keep.at + k : nullptr, next - k};
            if (!keep.at && k > 0) {  // a run in the middle of "all rows" needs its own list
                for (std::uint32_t i = k; i < next; ++i) s.some[i - k] = i;
                run.at = s.some;
            }
            add_run(reader, s, part, unit, run, at, bucket);
            k = next;
        }
    }
    // group_by columns as one number, indexed like the batch.
    void fold_codes(BlockReader<Table>& reader, const kernel::Selection& keep, std::uint32_t* out) const {
        bool first = true;
        for (const GroupKey& g : plan_.group_by) {
            if (g.by != GroupKey::By::Column) continue;
            const std::int64_t* v = reader.values(g.column).i;
            const std::int64_t base = g.column.def->first_code;
            const std::uint32_t codes = g.column.def->codes;
            if (first) kernel::each(keep, [&](std::uint32_t i) { out[i] = static_cast<std::uint32_t>(v[i] - base); });
            else kernel::each(keep, [&](std::uint32_t i) { out[i] = out[i] * codes + static_cast<std::uint32_t>(v[i] - base); });
            first = false;
        }
    }

    // Rows of one time bucket into their groups.
    void add_run(BlockReader<Table>& reader, Scratch& s, const Part& part, const Unit& unit,
                 const kernel::Selection& run, std::uint32_t at, std::int64_t bucket) {
        s.groups.move_to(bucket);
        if (codes_ == 1) {
            add_group(reader, s, part, unit, run, at, 0);
            if (weighs_time_) add_time(reader, s, run, at);
            return;
        }
        // Sort the rows by group first (count, then deal out). After that each
        // group is one list, and every function can use its fast loop on it.
        s.rows_of.resize(codes_);
        s.seen.clear();
        std::uint32_t* const rows_of = s.rows_of.data();
        const std::uint32_t* const codes = s.codes;
        kernel::each(run, [&](std::uint32_t i) {
            if (rows_of[codes[i]]++ == 0) s.seen.push_back(codes[i]);
        });
        std::uint32_t begin = 0;
        for (const std::uint32_t code : s.seen) begin += std::exchange(rows_of[code], begin);
        kernel::each(run, [&, sorted = s.sorted](std::uint32_t i) { sorted[rows_of[codes[i]]++] = i; });
        begin = 0;
        for (const std::uint32_t code : s.seen) {
            const std::uint32_t end = std::exchange(rows_of[code], 0);
            add_group(reader, s, part, unit, {s.sorted + begin, end - begin}, at, code);
            begin = end;
        }
    }
    // Rows of one group, for every function.
    void add_group(BlockReader<Table>& reader, Scratch& s, const Part& part, const Unit& unit,
                   const kernel::Selection& rows, std::uint32_t at, std::uint32_t code) {
        s.groups.touch(code);
        Tally* tallies = s.groups.tallies(code);
        for (std::size_t f = 0; f < plan_.select.size(); ++f) {
            const Select& what = plan_.select[f];
            if (what.fn == Fn::Twavg) continue;
            if (what.fn == Fn::Count && !what.column.def) {
                tallies[f].n += rows.n;
                continue;
            }
            const Column column = what.fn == Fn::Vwap ? Column{&def_.columns[trade_at::price], false} : what.column;
            const Values v = reader.values(column);
            kernel::Selection there = rows;  // the ones that have a value
            if (v.missing) {
                there.n = v.d ? kernel::keep_if(rows, s.present, [&](std::uint32_t i) { return v.d[i] == v.d[i]; })
                              : kernel::keep_if(rows, s.present, [&](std::uint32_t i) { return v.i[i] != kMissing; });
                there.at = s.present;
            }
            if (there.n == 0) continue;
            const auto place = [&](std::uint32_t i) {  // for first and last
                if (one_stock_per_group()) return static_cast<std::int64_t>(unit.block) * 65'536 + at + i;
                return reader.raw(kSeq)[at + i];
            };
            add_all(what.fn, reader, tallies[f], column, v, there, part.day, place, at);
        }
    }
    bool one_stock_per_group() const noexcept { return by_symbol_ || plan_.symbols.size() == 1; }

    // One function over the rows of one group.
    template <class Place>
    void add_all(Fn fn, BlockReader<Table>& reader, Tally& t, const Column& column, const Values& v,
                 const kernel::Selection& rows, std::uint32_t day, const Place& place, std::uint32_t at) const {
        const auto narrow = [&] {
            if (column.joined) return false;
            const Bounds b = reader.bounds(*column.def);
            return b.hi < kernel::kNarrow && b.lo > -kernel::kNarrow;
        };
        switch (fn) {
            case Fn::Count: t.n += rows.n; break;
            case Fn::Sum:
            case Fn::Avg:
                t.n += rows.n;
                if (v.d) kernel::each(rows, [&](std::uint32_t i) { t.real += v.d[i]; });
                else t.sum += kernel::sum(v.i, rows, narrow());
                break;
            case Fn::Min:
            case Fn::Max: {
                Tally best{.n = rows.n};
                const auto find = [&](const auto* x) {
                    auto value = x[rows[0]];
                    if (fn == Fn::Min) kernel::each(rows, [&](std::uint32_t i) { value = x[i] < value ? x[i] : value; });
                    else kernel::each(rows, [&](std::uint32_t i) { value = x[i] > value ? x[i] : value; });
                    return value;
                };
                best.value = v.d ? bits(find(v.d)) : find(v.i);
                merge(fn, v.d != nullptr, t, best);
                break;
            }
            case Fn::First:
            case Fn::Last: {
                const std::uint32_t i = rows[fn == Fn::First ? 0 : rows.n - 1];
                merge(fn, v.d != nullptr, t, {.n = 1, .value = v.d ? bits(v.d[i]) : v.i[i], .at = place(i), .day = day});
                t.n += rows.n - 1;
                break;
            }
            case Fn::Stddev: {
                // Distances from the first value are small and exact.
                const double n = rows.n;
                if (v.d) {
                    const double base = v.d[rows[0]];
                    double sum = 0, squares = 0;
                    kernel::each(rows, [&](std::uint32_t i) { sum += v.d[i] - base, squares += (v.d[i] - base) * (v.d[i] - base); });
                    add_spread(t, rows.n, base + sum / n, std::max(0.0, squares - sum * sum / n));
                } else {
                    const std::int64_t base = v.i[rows[0]];
                    Int128 sum = 0, squares = 0;
                    kernel::each(rows, [&](std::uint32_t i) {
                        const std::int64_t d = v.i[i] - base;
                        sum += d, squares += Int128{d} * d;
                    });
                    const long double s = static_cast<long double>(sum), all = n;
                    add_spread(t, rows.n, static_cast<double>(static_cast<long double>(base) + s / all),
                               static_cast<double>(std::max(0.0L, static_cast<long double>(squares) - s * s / all)));
                }
                break;
            }
            case Fn::Vwap: {
                const std::int64_t* qty = reader.raw(trade_at::qty) + at;
                const auto p = reader.raw_stats(trade_at::price), q = reader.raw_stats(trade_at::qty);
                const bool small = p.max < std::int64_t{1} << 31 && q.max < std::int64_t{1} << 31 && q.min >= 0 &&
                                   p.max * q.max < kernel::kNarrow;
                t.n += rows.n;
                t.sum += kernel::sum_product(v.i, qty, rows, small);
                t.weight += kernel::sum(qty, rows, small);
                break;
            }
            default: break;
        }
    }
    // twavg: each quote counts for as long as it lasted, cut to [from, to) and
    // shared out over the buckets it reaches into. The rows are of one bucket,
    // and that is where every quote but the last one also ends.
    void add_time(BlockReader<Table>& reader, Scratch& s, const kernel::Selection& rows, std::uint32_t at) {
        const std::int64_t* ts = reader.raw(kTs) + at;
        for (std::size_t f = 0; f < plan_.select.size(); ++f) {
            if (plan_.select[f].fn != Fn::Twavg) continue;
            const Values v = reader.values(plan_.select[f].column);
            Tally& t = s.groups.tallies(0)[f];
            Int128 sum = 0;
            std::int64_t weight = 0;
            kernel::each(kernel::Selection{rows.at, rows.n - 1}, [&](std::uint32_t i) {
                const std::int64_t lasted = ts[i + 1] - ts[i];
                if (v.d ? v.d[i] != v.d[i] : v.i[i] == kMissing) return;
                if (v.d) t.real += v.d[i] * static_cast<double>(lasted);
                else sum += Int128{v.i[i]} * lasted;
                weight += lasted;
            });
            t.sum += sum, t.weight += weight;
        }
        const std::uint32_t i = rows[rows.n - 1];
        const std::int64_t end = std::min(ts[i + 1], static_cast<std::int64_t>(plan_.to));
        for (std::int64_t start = std::max(ts[i], static_cast<std::int64_t>(plan_.from)); start < end;) {
            const std::int64_t bucket = width_ == 0 ? 0 : start / width_;
            const std::int64_t stop = width_ == 0 ? end : std::min(end, (bucket + 1) * width_);
            s.groups.move_to(bucket);
            s.groups.touch(0);
            for (std::size_t f = 0; f < plan_.select.size(); ++f) {
                if (plan_.select[f].fn != Fn::Twavg) continue;
                const Values v = reader.values(plan_.select[f].column);
                Tally& t = s.groups.tallies(0)[f];
                if (v.d ? v.d[i] != v.d[i] : v.i[i] == kMissing) continue;
                if (v.d) t.real += v.d[i] * static_cast<double>(stop - start);
                else t.sum += Int128{v.i[i]} * (stop - start);
                t.weight += stop - start;
            }
            start = stop;
        }
    }

    void add_rows(BlockReader<Table>& reader, const Part& part, const kernel::Selection& keep,
                  std::vector<std::int64_t>& cells) const {
        const std::size_t columns = plan_.select.size(), first = cells.size();
        cells.resize(first + keep.n * columns);
        for (std::size_t c = 0; c < columns; ++c) {
            const Column& column = plan_.select[c].column;
            std::int64_t* out = &cells[first + c];
            const auto fill = [&](auto&& value) {
                for (std::uint32_t k = 0; k < keep.n; ++k) out[k * columns] = value(keep[k]);
            };
            if (column.def->kind == Kind::Symbol) fill([&](std::uint32_t) { return std::int64_t{part.symbol}; });
            else if (column.def->kind == Kind::Day) fill([&](std::uint32_t) { return std::int64_t{part.day}; });
            else if (const Values v = reader.values(column); v.d) fill([&](std::uint32_t i) { return bits(v.d[i]); });
            else fill([&](std::uint32_t i) { return v.i[i]; });
        }
    }
    // Without order_by the first `limit` rows are enough: once the units up to
    // here have them, nobody needs to start a later one.
    void count_rows(std::size_t u) {
        const std::lock_guard lock(rows_mutex_);
        rows_done_.resize(units_.size(), -1);
        rows_done_[u] = static_cast<std::int64_t>(outputs_[u].cells.size() / plan_.select.size());
        while (next_done_ < units_.size() && rows_done_[next_done_] >= 0) {
            rows_ready_ += static_cast<std::uint64_t>(rows_done_[next_done_]);
            if (rows_ready_ >= plan_.limit) {
                last_unit_.store(std::min(next_done_, last_unit_.load()), std::memory_order_relaxed);
                return;
            }
            ++next_done_;
        }
    }

    // --- ordering ---

    // -1, 0 or 1. Missing values come last in both directions.
    static int compare(const Column& c, std::int64_t a, std::int64_t b, bool descending) noexcept {
        const bool fraction = c.def->kind == Kind::Real;
        const bool no_a = fraction ? std::isnan(real(a)) : a == kMissing, no_b = fraction ? std::isnan(real(b)) : b == kMissing;
        if (no_a || no_b) return no_a - no_b;
        const int order = fraction ? (real(a) > real(b)) - (real(a) < real(b)) : (a > b) - (a < b);
        return descending ? -order : order;
    }
    // Keeps the best `limit` rows, still in their original order.
    void keep_best(std::vector<std::int64_t>& cells) const {
        const std::size_t columns = plan_.select.size(), n = cells.size() / columns;
        if (n <= plan_.limit) return;
        std::vector<std::uint32_t> best = best_rows(cells);
        std::sort(best.begin(), best.end());
        for (std::size_t k = 0; k < best.size(); ++k)
            std::copy_n(&cells[best[k] * columns], columns, &cells[k * columns]);
        cells.resize(best.size() * columns);
    }
    std::vector<std::uint32_t> best_rows(const std::vector<std::int64_t>& cells) const {
        const std::size_t columns = plan_.select.size();
        std::vector<std::uint32_t> rows(cells.size() / columns);
        for (std::uint32_t i = 0; i < rows.size(); ++i) rows[i] = i;
        const std::size_t want = std::min<std::size_t>(rows.size(), plan_.limit);
        if (!plan_.order_by.empty())
            std::partial_sort(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(want), rows.end(),
                              [&](std::uint32_t a, std::uint32_t b) {
                                  for (const OrderBy& o : plan_.order_by)
                                      if (const int c = compare(plan_.select[o.output].column, cells[a * columns + o.output],
                                                                cells[b * columns + o.output], o.descending))
                                          return c < 0;
                                  return a < b;  // equal rows stay in the order of day, symbol and seq
                              });
        rows.resize(want);
        return rows;
    }

    // --- after the threads are done ---

    void collect_rows(Result& r) const {
        const std::size_t columns = plan_.select.size();
        std::vector<std::int64_t> all;
        for (const Output& o : outputs_) all.insert(all.end(), o.cells.begin(), o.cells.end());
        for (const std::uint32_t row : best_rows(all)) {
            auto& out = r.rows.emplace_back();
            for (std::size_t c = 0; c < columns; ++c) out.push_back(cell(*plan_.select[c].column.def, all[row * columns + c]));
        }
        if (plan_.order_by.empty() && all.size() / columns >= plan_.limit)
            r.notes.push_back("Stopped at the first " + std::to_string(plan_.limit) + " matching rows.");
        else if (r.stats.rows_matched > r.rows.size())
            r.notes.push_back("Showing " + std::to_string(r.rows.size()) + " of " + std::to_string(r.stats.rows_matched) + " matching rows.");
    }
    Cell cell(const ColumnDef& c, std::int64_t v) const {
        if (c.kind == Kind::Real) return std::isnan(real(v)) ? Cell{} : Cell{real(v)};
        if (v == kMissing) return {};
        switch (c.kind) {
            case Kind::Symbol: return plan_.symbols[static_cast<std::size_t>(v)];
            case Kind::Day: return plan_.days[static_cast<std::size_t>(v)];
            case Kind::Money: return static_cast<double>(v) / static_cast<double>(c.scale);
            case Kind::Choice: return choice_name(c, v);
            default: return v;
        }
    }

    struct Group {
        std::int64_t bucket = 0;
        std::uint32_t day = 0, symbol = 0, code = 0;
        bool operator==(const Group&) const = default;
    };
    struct GroupHash {
        std::size_t operator()(const Group& g) const noexcept {
            std::uint64_t h = static_cast<std::uint64_t>(g.bucket) * 0x9E3779B97F4A7C15U;
            h ^= (std::uint64_t{g.day} << 40 ^ std::uint64_t{g.symbol} << 20 ^ g.code) * 0xC2B2AE3D27D4EB4FU;
            return h ^ h >> 29;
        }
    };
    void collect_groups(Result& r) {
        const std::size_t functions = plan_.select.size();
        const bool by_day = std::any_of(plan_.group_by.begin(), plan_.group_by.end(),
                                        [](const GroupKey& g) { return g.by == GroupKey::By::Day; });
        std::unordered_map<Group, std::size_t, GroupHash> places;
        std::vector<Group> groups;
        std::vector<Tally> tallies;
        if (plan_.group_by.empty()) {  // one line, even when nothing matched
            groups.emplace_back(), tallies.resize(functions);
            places.emplace(Group{}, 0);
        }
        for (std::size_t u = 0; u < units_.size(); ++u) {
            const Part& part = parts_[units_[u].part];
            const GroupList& list = outputs_[u].groups;
            for (std::size_t k = 0; k < list.keys.size(); ++k) {
                const Group g{list.keys[k].bucket, by_day ? part.day : 0, by_symbol_ ? part.symbol : 0, list.keys[k].code};
                const auto [at, fresh] = places.try_emplace(g, groups.size());
                if (fresh) groups.push_back(g), tallies.resize(tallies.size() + functions);
                for (std::size_t f = 0; f < functions; ++f) {
                    const ColumnDef* d = plan_.select[f].column.def;
                    merge(plan_.select[f].fn, d && d->kind == Kind::Real, tallies[at->second * functions + f],
                          list.tallies[k * functions + f]);
                }
            }
        }
        std::vector<std::uint32_t> order(groups.size());
        for (std::uint32_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) { return key_less(groups[a], groups[b]); });
        const auto keys = plan_.group_by.size();
        const std::size_t want = std::min<std::size_t>(order.size(), plan_.limit);
        if (!plan_.order_by.empty()) {
            // The numbers to sort by, once per group. Names are already in order.
            std::vector<std::vector<Cell>> by(plan_.order_by.size());
            std::vector<std::uint32_t> rank(groups.size());
            for (std::uint32_t i = 0; i < order.size(); ++i) rank[order[i]] = i;
            for (std::size_t o = 0; o < by.size(); ++o)
                for (std::size_t g = 0; g < groups.size(); ++g) {
                    const std::size_t out = plan_.order_by[o].output;
                    if (out < keys) {
                        by[o].emplace_back(key_value(groups[g], out));
                        continue;
                    }
                    const Select& what = plan_.select[out - keys];
                    const Tally& t = tallies[g * functions + out - keys];
                    const bool name = what.fn != Fn::Count && what.column.def && what.column.def->kind == Kind::Choice;
                    by[o].push_back(name ? (t.n > 0 ? Cell{t.value} : Cell{}) : finish(what, t));
                }
            std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(want), order.end(),
                              [&](std::uint32_t a, std::uint32_t b) {
                                  for (std::size_t o = 0; o < by.size(); ++o) {
                                      const Cell &x = by[o][a], &y = by[o][b];
                                      if (x == y) continue;
                                      if (x.index() == 0 || y.index() == 0) return y.index() == 0;  // missing last
                                      return plan_.order_by[o].descending ? y < x : x < y;
                                  }
                                  return rank[a] < rank[b];
                              });
        }
        for (std::size_t i = 0; i < want; ++i) {
            const Group& g = groups[order[i]];
            auto& out = r.rows.emplace_back();
            for (std::size_t k = 0; k < keys; ++k) out.push_back(key_cell(g, k));
            for (std::size_t f = 0; f < functions; ++f) out.push_back(finish(plan_.select[f], tallies[order[i] * functions + f]));
        }
        if (groups.size() > want)
            r.notes.push_back("Showing " + std::to_string(want) + " of " + std::to_string(groups.size()) + " groups.");
    }
    // The number behind group_by[k], in an order that people expect.
    std::int64_t key_value(const Group& g, std::size_t k) const {
        switch (plan_.group_by[k].by) {
            case GroupKey::By::Bucket: return g.bucket;
            case GroupKey::By::Symbol: return g.symbol;
            case GroupKey::By::Day: return g.day;
            default: break;
        }
        std::uint32_t code = g.code;  // unfold: the last column changes fastest
        for (std::size_t i = plan_.group_by.size(); --i > k;)
            if (plan_.group_by[i].by == GroupKey::By::Column) code /= plan_.group_by[i].column.def->codes;
        const ColumnDef& c = *plan_.group_by[k].column.def;
        return static_cast<std::int64_t>(code % c.codes) + c.first_code;
    }
    bool key_less(const Group& a, const Group& b) const {
        for (std::size_t k = 0; k < plan_.group_by.size(); ++k)
            if (const auto x = key_value(a, k), y = key_value(b, k); x != y) return x < y;
        return false;
    }
    Cell key_cell(const Group& g, std::size_t k) const {
        const std::int64_t v = key_value(g, k);
        switch (plan_.group_by[k].by) {
            case GroupKey::By::Bucket: return v * width_;
            case GroupKey::By::Symbol: return plan_.symbols[static_cast<std::size_t>(v)];
            case GroupKey::By::Day: return plan_.days[static_cast<std::size_t>(v)];
            default: return choice_name(*plan_.group_by[k].column.def, v);
        }
    }

    const Plan& plan_;
    const RunOptions& options_;
    const TableDef& def_;
    std::chrono::steady_clock::time_point deadline_;
    std::vector<const Filter*> filters_, joined_filters_;
    std::uint32_t wanted_ = 0;  // stored quote columns for the join, as bits
    std::int64_t width_ = 0;    // of a time bucket; 0: none
    std::uint32_t codes_ = 1;   // how many combinations the group_by columns have
    bool by_symbol_ = false, weighs_time_ = false;
    std::vector<Part> parts_;
    std::vector<Unit> units_;
    std::uint64_t blocks_ = 0;
    std::vector<std::string> notes_;

    std::vector<Output> outputs_;
    std::atomic<std::uint64_t> cells_{0};
    std::atomic<std::size_t> last_unit_{~std::size_t{0}};
    std::mutex rows_mutex_;
    std::vector<std::int64_t> rows_done_;  // per unit; -1: not yet
    std::size_t next_done_ = 0;
    std::uint64_t rows_ready_ = 0;
};

}  // namespace detail

template <class Db>
Result run(const Db& db, const Plan& plan, Pool& pool, const RunOptions& options = {}) {
    const auto start = std::chrono::steady_clock::now();
    detail::Run<Db> query(db, plan, options);
    Result r = query(pool);
    for (std::string& note : plan_notes(plan)) r.notes.push_back(std::move(note));
    r.stats.micros = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    return r;
}

}  // namespace qb::query
