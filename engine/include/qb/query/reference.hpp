#pragma once
// The same questions, answered the slow and obvious way: every row on its own,
// plain loops, std::map, dollars as double. It shares the plan and the names
// with the fast engine, but none of its code, so a mistake has to be made
// twice to go unnoticed. Used by the tests and the benchmark.
#include <cmath>
#include <map>

#include "qb/query/result.hpp"

namespace qb::query {

template <class Db>
class ReferenceEngine {
    using Row = std::map<std::string, std::int64_t, std::less<>>;  // stored columns by name

public:
    ReferenceEngine(const Db& db, const Plan& plan) : db_(db), p_(plan) {}

    Result run() {
        Result r;
        r.columns = output_columns(p_);
        if (!p_.rows() && p_.group_by.empty()) groups_[{}];  // one line, even when nothing matches
        for (const std::string& day : p_.days)
            for (const std::string& symbol : p_.symbols) {
                const auto here = db_.symbols(day);
                if (std::find(here.begin(), here.end(), symbol) != here.end())
                    one_stock(day, symbol);
            }
        for (const auto& [key, seen] : groups_) {
            auto& out = r.rows.emplace_back(key);
            for (std::size_t i = 0; i < p_.select.size(); ++i)
                out.push_back(answer(p_.select[i], seen, i));
        }
        for (auto& row : rows_) r.rows.push_back(std::move(row));
        // Keys are compared as text or time by the map; choices sort by number.
        std::stable_sort(r.rows.begin(), r.rows.end(),
                         [&](const auto& a, const auto& b) { return before(a, b); });
        if (r.rows.size() > p_.limit) r.rows.resize(p_.limit);
        return r;
    }

private:
    struct Value {
        bool there = false;
        double number = 0;       // dollars, shares, a fraction ...
        std::int64_t whole = 0;  // the same, for columns that hold whole numbers
    };
    struct Seen {
        std::uint64_t rows = 0;
        std::vector<std::vector<Value>> values;  // per function, in the order of (day, seq)
        std::vector<std::pair<std::string, std::int64_t>> when;  // day and seq per row
        std::vector<std::vector<std::size_t>> row_of;            // which row each value came from
        std::vector<long double> weighted, weight;
    };

    std::vector<Row> read(const std::string& day, const std::string& symbol, TableId id) const {
        const auto& table = db_.table(day, symbol, table_def(id).name);
        std::vector<Row> out(table.rows());
        std::vector<std::int64_t> block(65'536 + 64);
        for (const ColumnDef& c : table_def(id).columns) {
            if (c.formula != Formula::None) continue;
            std::size_t at = 0;
            for (std::size_t b = 0; b < table.blocks(); ++b) {
                const std::uint32_t n = table.decode(table.column(c.name), b, block.data());
                for (std::uint32_t i = 0; i < n; ++i) out[at++][std::string(c.name)] = block[i];
            }
        }
        return out;
    }

    static Value value(const ColumnDef& c, const Row* row) {
        if (!row) return {};
        const auto get = [&](std::string_view name) { return row->find(name)->second; };
        const auto dollars = [](double units) { return units / 10'000.0; };
        const bool two_sided = c.formula == Formula::None || c.formula == Formula::Notional ||
                               c.formula == Formula::Imbalance ||
                               (get("bid") > 0 && get("ask") > 0);
        if (!two_sided) return {};
        switch (c.formula) {
            case Formula::Spread:
                return {true, dollars(static_cast<double>(get("ask") - get("bid")))};
            case Formula::Mid:
                return {true, static_cast<double>(get("ask") + get("bid")) / 20'000.0};
            case Formula::Imbalance: {
                const auto b = static_cast<double>(get("bid_qty")),
                           a = static_cast<double>(get("ask_qty"));
                return a + b > 0 ? Value{true, (b - a) / (b + a)} : Value{};
            }
            case Formula::Notional:
                return get("price") > 0
                           ? Value{true, dollars(static_cast<double>(get("price") * get("qty")))}
                           : Value{};
            default: break;
        }
        const std::int64_t v = get(c.name);
        if (c.name == "bid" || c.name == "ask" || c.name == "price")
            return v > 0 ? Value{true, dollars(static_cast<double>(v))} : Value{};
        return {true, static_cast<double>(v), v};
    }

    // A condition, from the values as the plan wrote them.
    static bool holds(const Filter& f, const Value& v) {
        if (!v.there) return false;
        const auto same = [&](const qb::query::Value& wanted) -> std::partial_ordering {
            const ColumnDef& c = *f.column.def;
            if (const auto* name = std::get_if<std::string>(&wanted)) {
                if (c.kind == Kind::Time) {
                    std::uint64_t ns = 0;
                    parse_time(*name, ns);
                    return v.whole <=> static_cast<std::int64_t>(ns);
                }
                return choice_name(c, v.whole) == *name ? std::partial_ordering::equivalent
                                                        : std::partial_ordering::unordered;
            }
            if (const auto* i = std::get_if<std::int64_t>(&wanted);
                i && c.kind != Kind::Money && c.kind != Kind::Real)
                return v.whole <=> *i;
            return v.number <=>
                   std::visit(
                       [](const auto& x) {
                           if constexpr (std::is_same_v<std::decay_t<decltype(x)>, std::string>)
                               return 0.0;
                           else return static_cast<double>(x);
                       },
                       wanted);
        };
        const auto first = same(f.values[0]);
        switch (f.op) {
            case Op::Eq: return first == 0;
            case Op::Ne: return first != 0;
            case Op::Lt: return first < 0;
            case Op::Le: return first <= 0;
            case Op::Gt: return first > 0;
            case Op::Ge: return first >= 0;
            default:
                return std::any_of(f.values.begin(), f.values.end(),
                                   [&](const auto& w) { return same(w) == 0; });
        }
    }

    void one_stock(const std::string& day, const std::string& symbol) {
        const std::vector<Row> rows = read(day, symbol, p_.table);
        const std::vector<Row> quotes =
            p_.asof.empty() ? std::vector<Row>{} : read(day, symbol, TableId::Quotes);
        const auto from = static_cast<std::int64_t>(p_.from), to = static_cast<std::int64_t>(p_.to);
        std::size_t quote = 0;  // how many quotes came before this row
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const Row& row = rows[i];
            const std::int64_t ts = row.find("ts")->second, seq = row.find("seq")->second;
            while (quote < quotes.size() && quotes[quote].find("seq")->second < seq) ++quote;
            const Row* joined = quote > 0 ? &quotes[quote - 1] : nullptr;
            const auto get = [&](const Column& c) {
                return value(*c.def, c.joined ? joined : &row);
            };
            if (!std::all_of(p_.where.begin(), p_.where.end(),
                             [&](const Filter& f) { return holds(f, get(f.column)); }))
                continue;

            if (p_.uses(Fn::Twavg)) {  // walk through the time this quote lasted, bucket by bucket
                const std::int64_t end =
                    std::min(i + 1 < rows.size() ? rows[i + 1].find("ts")->second : to, to);
                for (std::int64_t t = std::max(ts, from); t < end;) {
                    std::int64_t stop = end;
                    for (const GroupKey& g : p_.group_by)
                        if (g.by == GroupKey::By::Bucket) {
                            const auto w = static_cast<std::int64_t>(g.width);
                            stop = std::min(end, t - t % w + w);
                        }
                    Seen& s = group(day, symbol, row, t);
                    for (std::size_t f = 0; f < p_.select.size(); ++f)
                        if (p_.select[f].fn == Fn::Twavg)
                            if (const Value v = get(p_.select[f].column); v.there)
                                s.weighted[f] += static_cast<long double>(v.number) *
                                                 static_cast<long double>(stop - t),
                                    s.weight[f] += static_cast<long double>(stop - t);
                    t = stop;
                }
            }
            if (ts < from || ts >= to) continue;
            if (p_.rows()) {
                auto& out = rows_.emplace_back();
                for (const Select& s : p_.select) {
                    if (s.column.def->kind == Kind::Symbol) out.emplace_back(symbol);
                    else if (s.column.def->kind == Kind::Day) out.emplace_back(day);
                    else out.push_back(cell(*s.column.def, get(s.column)));
                }
                continue;
            }
            Seen& s = group(day, symbol, row, ts);
            ++s.rows;
            s.when.emplace_back(day, seq);
            for (std::size_t f = 0; f < p_.select.size(); ++f) {
                const Select& what = p_.select[f];
                if (what.fn == Fn::Vwap) {
                    const Value price = value(*find_column(table_def(p_.table), "price"), &row);
                    const auto qty = static_cast<long double>(row.find("qty")->second);
                    if (price.there)
                        s.weighted[f] += static_cast<long double>(price.number) * qty,
                            s.weight[f] += qty;
                } else if (what.column.def) {
                    if (const Value v = get(what.column); v.there)
                        s.values[f].push_back(v), s.row_of[f].push_back(s.when.size() - 1);
                }
            }
        }
    }

    Seen& group(const std::string& day, const std::string& symbol, const Row& row,
                std::int64_t ts) {
        std::vector<Cell> key;
        for (const GroupKey& g : p_.group_by) {
            if (g.by == GroupKey::By::Bucket)
                key.emplace_back(ts - ts % static_cast<std::int64_t>(g.width));
            if (g.by == GroupKey::By::Symbol) key.emplace_back(symbol);
            if (g.by == GroupKey::By::Day) key.emplace_back(day);
            if (g.by == GroupKey::By::Column)
                key.emplace_back(choice_name(*g.column.def, row.find(g.column.def->name)->second));
        }
        Seen& s = groups_[key];
        if (s.values.empty()) {
            s.values.resize(p_.select.size()), s.row_of.resize(p_.select.size());
            s.weighted.resize(p_.select.size()), s.weight.resize(p_.select.size());
        }
        return s;
    }

    static Cell cell(const ColumnDef& c, const Value& v) {
        if (!v.there) return {};
        if (c.kind == Kind::Money || c.kind == Kind::Real) return v.number;
        if (c.kind == Kind::Choice) return choice_name(c, v.whole);
        return v.whole;
    }

    static Cell answer(const Select& what, const Seen& s, std::size_t f) {
        if (what.fn == Fn::Count && !what.column.def) return static_cast<std::int64_t>(s.rows);
        if (s.values.empty()) return what.fn == Fn::Count ? Cell{std::int64_t{0}} : Cell{};
        if (what.fn == Fn::Vwap || what.fn == Fn::Twavg)
            return s.weight[f] > 0 ? Cell{static_cast<double>(s.weighted[f] / s.weight[f])}
                                   : Cell{};
        const auto& v = s.values[f];
        const ColumnDef& c = *what.column.def;
        if (what.fn == Fn::Count) return static_cast<std::int64_t>(v.size());
        if (v.empty()) return {};
        long double sum = 0, squares = 0;
        std::int64_t whole = 0;
        for (const Value& x : v)
            sum += static_cast<long double>(x.number),
                whole += c.kind == Kind::Shares ? x.whole : 0;
        const auto n = static_cast<long double>(v.size());
        const auto less = [&](const Value& a, const Value& b) {
            return c.kind == Kind::Money || c.kind == Kind::Real ? a.number < b.number
                                                                 : a.whole < b.whole;
        };
        const auto when = [&](std::size_t k) { return s.when[s.row_of[f][k]]; };
        std::size_t first = 0, last = 0;
        for (std::size_t k = 1; k < v.size(); ++k) {
            if (when(k) < when(first)) first = k;
            if (when(k) > when(last)) last = k;
        }
        switch (what.fn) {
            case Fn::Sum:
                return c.kind == Kind::Shares ? Cell{whole} : Cell{static_cast<double>(sum)};
            case Fn::Avg: return static_cast<double>(sum / n);
            case Fn::Min: return cell(c, *std::min_element(v.begin(), v.end(), less));
            case Fn::Max: return cell(c, *std::max_element(v.begin(), v.end(), less));
            case Fn::First: return cell(c, v[first]);
            case Fn::Last: return cell(c, v[last]);
            default: break;
        }
        if (v.size() < 2) return {};
        for (const Value& x : v)
            squares += (static_cast<long double>(x.number) - sum / n) *
                       (static_cast<long double>(x.number) - sum / n);
        return static_cast<double>(std::sqrt(squares / (n - 1)));
    }

    // Order of the answer: order_by, then the group keys.
    bool before(const std::vector<Cell>& a, const std::vector<Cell>& b) const {
        for (const OrderBy& o : p_.order_by) {
            const Column* c = o.output < p_.group_by.size()
                                  ? &p_.group_by[o.output].column
                                  : &p_.select[o.output - p_.group_by.size()].column;
            const int sign = compare(a[o.output], b[o.output], c->def);
            const bool missing = a[o.output].index() == 0 || b[o.output].index() == 0;
            if (sign != 0) return o.descending && !missing ? sign > 0 : sign < 0;
        }
        for (std::size_t k = 0; k < p_.group_by.size(); ++k)
            if (const int sign = compare(a[k], b[k], p_.group_by[k].column.def); sign != 0)
                return sign < 0;
        return false;
    }
    static int compare(const Cell& a, const Cell& b, const ColumnDef* c) {
        if (a == b) return 0;
        if (a.index() == 0) return 1;
        if (b.index() == 0) return -1;
        if (c && c->kind == Kind::Choice &&
            a.index() == 3) {  // names sort by the number behind them
            const auto number = [&](const Cell& x) {
                for (std::int64_t v = c->first_code; v < c->first_code + c->codes; ++v)
                    if (choice_name(*c, v) == std::get<std::string>(x)) return v;
                return std::int64_t{-1000};
            };
            return number(a) < number(b) ? -1 : 1;
        }
        return a < b ? -1 : 1;
    }

    const Db& db_;
    const Plan& p_;
    std::map<std::vector<Cell>, Seen> groups_;
    std::vector<std::vector<Cell>> rows_;
};

template <class Db>
Result run_reference(const Db& db, const Plan& plan) {
    return ReferenceEngine<Db>(db, plan).run();
}

}  // namespace qb::query
