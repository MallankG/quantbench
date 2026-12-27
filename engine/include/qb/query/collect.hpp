#pragma once
// Puts the answer together from what the units found: which rows or groups are
// in it, in which order, and as which kind of number.
#include <unordered_map>

#include "qb/query/groups.hpp"

namespace qb::query {

// For plans that ask for rows. A row is one number per selected column; which
// kind of number, the column knows.
class RowPicker {
public:
    explicit RowPicker(const Plan& plan) : plan_(plan) {}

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
    // The answer from the rows of all units, one after the other.
    void answer(const std::vector<std::int64_t>& all, Result& r) const {
        const std::size_t columns = plan_.select.size();
        for (const std::uint32_t row : best_rows(all)) {
            auto& out = r.rows.emplace_back();
            for (std::size_t c = 0; c < columns; ++c)
                out.push_back(cell(*plan_.select[c].column.def, all[row * columns + c]));
        }
        if (plan_.order_by.empty() && all.size() / columns >= plan_.limit)
            r.notes.push_back("Stopped at the first " + std::to_string(plan_.limit) +
                              " matching rows.");
        else if (r.stats.rows_matched > r.rows.size())
            r.notes.push_back("Showing " + std::to_string(r.rows.size()) + " of " +
                              std::to_string(r.stats.rows_matched) + " matching rows.");
    }

private:
    // -1, 0 or 1. Missing values come last in both directions.
    static int compare(const Column& c, std::int64_t a, std::int64_t b, bool descending) noexcept {
        const bool fraction = c.def->kind == Kind::Real;
        const bool no_a = fraction ? std::isnan(real(a)) : a == kMissing,
                   no_b = fraction ? std::isnan(real(b)) : b == kMissing;
        if (no_a || no_b) return no_a - no_b;
        const int order = fraction ? (real(a) > real(b)) - (real(a) < real(b)) : (a > b) - (a < b);
        return descending ? -order : order;
    }
    std::vector<std::uint32_t> best_rows(const std::vector<std::int64_t>& cells) const {
        const std::size_t columns = plan_.select.size();
        std::vector<std::uint32_t> rows(cells.size() / columns);
        for (std::uint32_t i = 0; i < rows.size(); ++i) rows[i] = i;
        const std::size_t want = std::min<std::size_t>(rows.size(), plan_.limit);
        if (!plan_.order_by.empty())
            std::partial_sort(
                rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(want), rows.end(),
                [&](std::uint32_t a, std::uint32_t b) {
                    for (const OrderBy& o : plan_.order_by)
                        if (const int c = compare(plan_.select[o.output].column,
                                                  cells[a * columns + o.output],
                                                  cells[b * columns + o.output], o.descending))
                            return c < 0;
                    return a < b;  // equal rows stay in the order of day, symbol and seq
                });
        rows.resize(want);
        return rows;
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

    const Plan& plan_;
};

// For plans with functions: the same group can come from many units.
class GroupCollector {
public:
    explicit GroupCollector(const Plan& plan) : plan_(plan) {
        for (const GroupKey& g : plan_.group_by) {
            by_day_ |= g.by == GroupKey::By::Day;
            by_symbol_ |= g.by == GroupKey::By::Symbol;
        }
        if (plan_.group_by.empty()) {  // one line, even when nothing matched
            groups_.emplace_back(), tallies_.resize(plan_.select.size());
            places_.emplace(Group{}, 0);
        }
    }

    // The groups of the next unit. Units must come in order: that keeps sums of
    // fractions the same for any number of threads.
    void add(std::uint32_t day, std::uint32_t symbol, const GroupList& list) {
        const std::size_t functions = plan_.select.size();
        for (std::size_t k = 0; k < list.keys.size(); ++k) {
            const Group g{list.keys[k].bucket, by_day_ ? day : 0, by_symbol_ ? symbol : 0,
                          list.keys[k].code};
            const auto [at, fresh] = places_.try_emplace(g, groups_.size());
            if (fresh) groups_.push_back(g), tallies_.resize(tallies_.size() + functions);
            for (std::size_t f = 0; f < functions; ++f) {
                const ColumnDef* d = plan_.select[f].column.def;
                merge(plan_.select[f].fn, d && d->kind == Kind::Real,
                      tallies_[at->second * functions + f], list.tallies[k * functions + f]);
            }
        }
    }
    void answer(Result& r) const {
        const std::size_t functions = plan_.select.size();
        std::vector<std::uint32_t> order(groups_.size());
        for (std::uint32_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            return key_less(groups_[a], groups_[b]);
        });
        const auto keys = plan_.group_by.size();
        const std::size_t want = std::min<std::size_t>(order.size(), plan_.limit);
        if (!plan_.order_by.empty()) {
            // The numbers to sort by, once per group. Names are already in order.
            std::vector<std::vector<Cell>> by(plan_.order_by.size());
            std::vector<std::uint32_t> rank(groups_.size());
            for (std::uint32_t i = 0; i < order.size(); ++i) rank[order[i]] = i;
            for (std::size_t o = 0; o < by.size(); ++o)
                for (std::size_t g = 0; g < groups_.size(); ++g) {
                    const std::size_t out = plan_.order_by[o].output;
                    if (out < keys) {
                        by[o].emplace_back(key_value(groups_[g], out));
                        continue;
                    }
                    const Select& what = plan_.select[out - keys];
                    const Tally& t = tallies_[g * functions + out - keys];
                    const bool name = what.fn != Fn::Count && what.column.def &&
                                      what.column.def->kind == Kind::Choice;
                    by[o].push_back(name ? (t.n > 0 ? Cell{t.value} : Cell{}) : finish(what, t));
                }
            std::partial_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(want),
                              order.end(), [&](std::uint32_t a, std::uint32_t b) {
                                  for (std::size_t o = 0; o < by.size(); ++o) {
                                      const Cell &x = by[o][a], &y = by[o][b];
                                      if (x == y) continue;
                                      if (x.index() == 0 || y.index() == 0)
                                          return y.index() == 0;  // missing last
                                      return plan_.order_by[o].descending ? y < x : x < y;
                                  }
                                  return rank[a] < rank[b];
                              });
        }
        for (std::size_t i = 0; i < want; ++i) {
            const Group& g = groups_[order[i]];
            auto& out = r.rows.emplace_back();
            for (std::size_t k = 0; k < keys; ++k) out.push_back(key_cell(g, k));
            for (std::size_t f = 0; f < functions; ++f)
                out.push_back(finish(plan_.select[f], tallies_[order[i] * functions + f]));
        }
        if (groups_.size() > want)
            r.notes.push_back("Showing " + std::to_string(want) + " of " +
                              std::to_string(groups_.size()) + " groups.");
    }

private:
    struct Group {
        std::int64_t bucket = 0;
        std::uint32_t day = 0, symbol = 0, code = 0;
        bool operator==(const Group&) const = default;
    };
    struct GroupHash {
        std::size_t operator()(const Group& g) const noexcept {
            std::uint64_t h = static_cast<std::uint64_t>(g.bucket) * 0x9E3779B97F4A7C15U;
            h ^= (std::uint64_t{g.day} << 40 ^ std::uint64_t{g.symbol} << 20 ^ g.code) *
                 0xC2B2AE3D27D4EB4FU;
            return h ^ h >> 29;
        }
    };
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
            if (plan_.group_by[i].by == GroupKey::By::Column)
                code /= plan_.group_by[i].column.def->codes;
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
            case GroupKey::By::Bucket:
                return v * static_cast<std::int64_t>(plan_.group_by[k].width);
            case GroupKey::By::Symbol: return plan_.symbols[static_cast<std::size_t>(v)];
            case GroupKey::By::Day: return plan_.days[static_cast<std::size_t>(v)];
            default: return choice_name(*plan_.group_by[k].column.def, v);
        }
    }

    const Plan& plan_;
    bool by_day_ = false, by_symbol_ = false;
    std::unordered_map<Group, std::size_t, GroupHash> places_;
    std::vector<Group> groups_;
    std::vector<Tally> tallies_;  // functions for each group
};

}  // namespace qb::query
