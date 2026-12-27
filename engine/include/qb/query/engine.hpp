#pragma once
// Runs a plan. The work is cut into units of one block of one table; threads
// take units, and the results are put together in the order of the units, so
// the answer is the same for any number of threads.
//
// Inside a unit, 2,048 rows at a time go through the same steps: decode only
// the columns that are needed, compute, keep the rows that match, add up.
#include <chrono>

#include "qb/query/collect.hpp"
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
    std::uint32_t selected[kBatch + 4], some[kBatch], present[kBatch], codes[kBatch],
        sorted[kBatch];
    std::vector<std::uint32_t>
        rows_of;  // per code: how many rows of the run, then where its list ends
    std::vector<std::uint32_t> seen;  // the codes of the run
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
        : plan_(plan),
          options_(options),
          def_(table_def(plan.table)),
          picker_(plan),
          deadline_(std::chrono::steady_clock::now() + options.max_time) {
        for (const Filter& f : plan_.where)
            (f.column.joined ? joined_filters_ : filters_).push_back(&f);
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
        r.stats.threads = pool.run(
            options_.threads, units_.size(), [&](std::size_t u) { work(u); }, options_.split);
        for (const Output& o : outputs_) {
            r.stats.rows_scanned += o.scanned, r.stats.rows_matched += o.matched;
            r.stats.blocks_read += o.read;
        }
        r.stats.blocks_skipped = blocks_ - r.stats.blocks_read;
        if (plan_.rows()) {
            std::vector<std::int64_t> all;
            for (const Output& o : outputs_) all.insert(all.end(), o.cells.begin(), o.cells.end());
            picker_.answer(all, r);
        } else {
            GroupCollector groups(plan_);
            for (std::size_t u = 0; u < units_.size(); ++u) {
                const Part& part = parts_[units_[u].part];
                groups.add(part.day, part.symbol, outputs_[u].groups);
            }
            groups.answer(r);
        }
        return r;
    }

private:
    // --- before the threads start ---

    static std::uint32_t inputs(
        const ColumnDef& c) {  // stored quote columns behind one column, as bits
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
        const auto from = static_cast<std::int64_t>(plan_.from),
                   to = static_cast<std::int64_t>(plan_.to);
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
                outside |= std::max(ts.min, from) < kSessionOpen ||
                           std::min(ts.max, to - 1) >= kSessionClose;
                reader.open(b);
                if (!std::all_of(filters_.begin(), filters_.end(), [&](const Filter* f) {
                        return can_match(reader.bounds(*f->column.def), f->test);
                    }))
                    continue;
                units_.push_back({p, b, carries ? carry.carry : kNoRow});
                rows += ts.rows;
            }
        }
        if (outside)
            notes_.push_back("This includes time outside the regular session, 09:30 to 16:00.");
        if (rows > options_.max_rows_scanned)
            throw Refusal("too_much_work",
                          "This question reads " + std::to_string(rows) + " rows; the limit is " +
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
            throw Refusal("too_much_work",
                          "This question took longer than " +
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
        const auto from = static_cast<std::int64_t>(plan_.from),
                   to = static_cast<std::int64_t>(plan_.to);
        const auto time = reader.raw_stats(kTs);
        const auto first_at = [&](std::int64_t t) {
            const std::int64_t* ts = reader.raw(kTs);
            return static_cast<std::uint32_t>(std::lower_bound(ts, ts + reader.rows(), t) - ts);
        };
        if (time.min < from) begin = first_at(from);
        if (time.max >= to) end = first_at(to);
        out.scanned = end - begin;
        if (weighs_time_) {  // a quote ends where the next one starts, which may be in the next
                             // block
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
            if (const auto keep = select(reader, s, 1, tests); keep.n > 0)
                add_time(reader, s, keep, unit.carry);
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
                if (plan_.order_by.empty() && out.cells.size() >= plan_.limit * plan_.select.size())
                    break;
                if (out.cells.size() > (4 * plan_.limit + 4096) * plan_.select.size())
                    picker_.keep_best(out.cells);
            }
        }
        if (!rows) {
            s.groups.close();
            if (cells_.fetch_add(out.groups.tallies.size(), std::memory_order_relaxed) +
                    out.groups.tallies.size() >
                options_.max_cells)
                throw Refusal("too_many_groups",
                              "This question makes too many groups. Use a wider bucket, or ask "
                              "about less time.");
        } else if (plan_.order_by.empty()) {
            count_rows(u);
        } else {
            picker_.keep_best(out.cells);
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
                keep.n = kernel::keep_if(keep, s.selected,
                                         [&](std::uint32_t i) { return t.pass_real(v.d[i]); });
            } else if (t.is == Test::Is::Range) {
                keep.n = keep.at
                             ? kernel::keep_if(keep, s.selected,
                                               [&](std::uint32_t i) {
                                                   return static_cast<unsigned>(v.i[i] >= t.lo) &
                                                          static_cast<unsigned>(v.i[i] <= t.hi);
                                               })
                             : kernel::select_range(v.i, n, t.lo, t.hi, s.selected);
            } else {
                keep.n = kernel::keep_if(keep, s.selected,
                                         [&](std::uint32_t i) { return t.pass(v.i[i]); });
            }
            keep.at = s.selected;
            return keep.n > 0;
        };
        for (const Filter* f : tests)
            if (!apply(f)) return keep;
        if (wanted_ != 0) reader.join(keep, wanted_);
        for (const Filter* f : joined_filters_)
            if (!apply(f)) return keep;
        if (keep.n == n)
            keep.at = nullptr;  // everything passed: the loops without a list are faster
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
                    throw std::runtime_error("the column " + std::string(c.name) +
                                             " holds a value outside its list");
            }
        for (const Select& s : plan_.select) {
            const ColumnDef* c = s.column.def;
            if (!c || s.column.joined || c->kind == Kind::Symbol || c->kind == Kind::Day) continue;
            const Bounds b = reader.bounds(*c);  // refuses a notional that does not fit
            if (s.fn == Fn::Stddev && c->kind != Kind::Real &&
                b.hi / 2 - b.lo / 2 > std::int64_t{1} << 54)
                throw Refusal("too_large", "stddev: the numbers are too far apart.");
        }
    }

    void add_groups(BlockReader<Table>& reader, Scratch& s, const Part& part, const Unit& unit,
                    const kernel::Selection& keep, std::uint32_t at) {
        if (codes_ > 1) fold_codes(reader, keep, s.codes);
        if (width_ == 0) return add_run(reader, s, part, unit, keep, at, 0);
        const std::int64_t* ts = reader.raw(kTs) + at;
        for (std::uint32_t k = 0;
             k < keep.n;) {  // rows are in time order: cut where the bucket changes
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
    void fold_codes(BlockReader<Table>& reader, const kernel::Selection& keep,
                    std::uint32_t* out) const {
        bool first = true;
        for (const GroupKey& g : plan_.group_by) {
            if (g.by != GroupKey::By::Column) continue;
            const std::int64_t* v = reader.values(g.column).i;
            const std::int64_t base = g.column.def->first_code;
            const std::uint32_t codes = g.column.def->codes;
            if (first)
                kernel::each(keep, [&](std::uint32_t i) {
                    out[i] = static_cast<std::uint32_t>(v[i] - base);
                });
            else
                kernel::each(keep, [&](std::uint32_t i) {
                    out[i] = out[i] * codes + static_cast<std::uint32_t>(v[i] - base);
                });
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
        kernel::each(run,
                     [&, sorted = s.sorted](std::uint32_t i) { sorted[rows_of[codes[i]]++] = i; });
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
            const Column column =
                what.fn == Fn::Vwap ? Column{&def_.columns[trade_at::price], false} : what.column;
            const Values v = reader.values(column);
            kernel::Selection there = rows;  // the ones that have a value
            if (v.missing) {
                there.n = v.d ? kernel::keep_if(rows, s.present,
                                                [&](std::uint32_t i) { return v.d[i] == v.d[i]; })
                              : kernel::keep_if(rows, s.present, [&](std::uint32_t i) {
                                    return v.i[i] != kMissing;
                                });
                there.at = s.present;
            }
            if (there.n == 0) continue;
            const auto place = [&](std::uint32_t i) {  // for first and last
                if (one_stock_per_group())
                    return static_cast<std::int64_t>(unit.block) * 65'536 + at + i;
                return reader.raw(kSeq)[at + i];
            };
            add_all(what.fn, reader, tallies[f], column, v, there, part.day, place, at);
        }
    }
    bool one_stock_per_group() const noexcept { return by_symbol_ || plan_.symbols.size() == 1; }

    // One function over the rows of one group.
    template <class Place>
    void add_all(Fn fn, BlockReader<Table>& reader, Tally& t, const Column& column, const Values& v,
                 const kernel::Selection& rows, std::uint32_t day, const Place& place,
                 std::uint32_t at) const {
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
                    if (fn == Fn::Min)
                        kernel::each(rows,
                                     [&](std::uint32_t i) { value = x[i] < value ? x[i] : value; });
                    else
                        kernel::each(rows,
                                     [&](std::uint32_t i) { value = x[i] > value ? x[i] : value; });
                    return value;
                };
                best.value = v.d ? bits(find(v.d)) : find(v.i);
                merge(fn, v.d != nullptr, t, best);
                break;
            }
            case Fn::First:
            case Fn::Last: {
                const std::uint32_t i = rows[fn == Fn::First ? 0 : rows.n - 1];
                merge(fn, v.d != nullptr, t,
                      {.n = 1, .value = v.d ? bits(v.d[i]) : v.i[i], .at = place(i), .day = day});
                t.n += rows.n - 1;
                break;
            }
            case Fn::Stddev: {
                // Distances from the first value are small and exact.
                const double n = rows.n;
                if (v.d) {
                    const double base = v.d[rows[0]];
                    double sum = 0, squares = 0;
                    kernel::each(rows, [&](std::uint32_t i) {
                        sum += v.d[i] - base, squares += (v.d[i] - base) * (v.d[i] - base);
                    });
                    add_spread(t, rows.n, base + sum / n, std::max(0.0, squares - sum * sum / n));
                } else {
                    const std::int64_t base = v.i[rows[0]];
                    Int128 sum = 0, squares = 0;
                    kernel::each(rows, [&](std::uint32_t i) {
                        const std::int64_t d = v.i[i] - base;
                        sum += d, squares += Int128{d} * d;
                    });
                    const long double s = static_cast<long double>(sum), all = n;
                    add_spread(t, rows.n,
                               static_cast<double>(static_cast<long double>(base) + s / all),
                               static_cast<double>(std::max(
                                   0.0L, static_cast<long double>(squares) - s * s / all)));
                }
                break;
            }
            case Fn::Vwap: {
                const std::int64_t* qty = reader.raw(trade_at::qty) + at;
                const auto p = reader.raw_stats(trade_at::price),
                           q = reader.raw_stats(trade_at::qty);
                const bool small = p.max < std::int64_t{1} << 31 && q.max < std::int64_t{1} << 31 &&
                                   q.min >= 0 && p.max * q.max < kernel::kNarrow;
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
    void add_time(BlockReader<Table>& reader, Scratch& s, const kernel::Selection& rows,
                  std::uint32_t at) {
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
        for (std::int64_t start = std::max(ts[i], static_cast<std::int64_t>(plan_.from));
             start < end;) {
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
            if (column.def->kind == Kind::Symbol)
                fill([&](std::uint32_t) { return std::int64_t{part.symbol}; });
            else if (column.def->kind == Kind::Day)
                fill([&](std::uint32_t) { return std::int64_t{part.day}; });
            else if (const Values v = reader.values(column); v.d)
                fill([&](std::uint32_t i) { return bits(v.d[i]); });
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
                last_unit_.store(std::min(next_done_, last_unit_.load()),
                                 std::memory_order_relaxed);
                return;
            }
            ++next_done_;
        }
    }

    const Plan& plan_;
    const RunOptions& options_;
    const TableDef& def_;
    const RowPicker picker_;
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
    r.stats.micros =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    return r;
}

}  // namespace qb::query
