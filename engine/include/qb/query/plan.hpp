#pragma once
// A question about the data as typed values, and the only way in from JSON.
//
// parse_plan() trusts nothing: every key, name and number is checked against
// what exists, so the engine behind it can trust the plan. Days and symbols are
// looked up in the catalog and never become part of a path.
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>
#include <variant>
#include <vector>

#include "nlohmann/json.hpp"
#include "qb/query/schema.hpp"

namespace qb::query {

// What exists. Made once from a database, then only read.
struct Catalog {
    std::vector<std::string> days;                            // sorted
    std::map<std::string, std::vector<std::string>> symbols;  // per day, sorted

    std::vector<std::string> all_symbols() const {
        std::vector<std::string> out;
        for (const auto& [day, names] : symbols) out.insert(out.end(), names.begin(), names.end());
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }
    bool has(const std::string& day, const std::string& symbol) const {
        const auto d = symbols.find(day);
        return d != symbols.end() && std::binary_search(d->second.begin(), d->second.end(), symbol);
    }
};
template <class Db>
Catalog catalog_of(const Db& db) {
    Catalog c;
    c.days = db.days();
    std::sort(c.days.begin(), c.days.end());
    for (const std::string& day : c.days) {
        auto names = db.symbols(day);
        std::sort(names.begin(), names.end());
        c.symbols.emplace(day, std::move(names));
    }
    return c;
}

// A refusal: a short code for programs, a sentence for people, and what would
// have been fine instead.
struct Refusal : std::runtime_error {
    Refusal(std::string c, const std::string& message, std::vector<std::string> ok = {})
        : std::runtime_error(message), code(std::move(c)), choices(std::move(ok)) {}
    std::string code;
    std::vector<std::string> choices;
};

struct Limits {
    std::size_t bytes = 64 * 1024;  // of JSON text
    std::size_t days = 64, symbols = 64, conditions = 16, in_values = 256;
    std::size_t groups = 4, selects = 16, orders = 4;
    std::uint64_t rows = 1'000;  // in the answer
};

struct Column {
    const ColumnDef* def = nullptr;
    bool joined = false;  // from the quote that the as-of join found
    std::string name() const { return (joined ? "quote." : "") + std::string(def->name); }
    bool operator==(const Column&) const = default;
};

enum class Op : std::uint8_t { Eq, Ne, Lt, Le, Gt, Ge, In };
inline constexpr std::string_view kOpNames[] = {"=", "!=", "<", "<=", ">", ">=", "in"};

using Value = std::variant<std::int64_t, double, std::string>;  // as the plan wrote it

// A condition in the column's own whole units, so that a scan never compares
// rounded dollars. "spread > 0.01" becomes "101 to the largest number".
struct Test {
    enum class Is : std::uint8_t { Range, NotEqual, OneOf } is = Is::Range;
    std::int64_t lo = kMissing + 1, hi = std::numeric_limits<std::int64_t>::max();  // both included
    std::vector<std::int64_t> set;                                                  // OneOf, sorted
    double real_lo = -std::numeric_limits<double>::infinity();  // for Kind::Real
    double real_hi = std::numeric_limits<double>::infinity();

    bool pass(std::int64_t v) const noexcept {
        if (v == kMissing) return false;
        switch (is) {
            case Is::Range: return v >= lo && v <= hi;
            case Is::NotEqual: return v != lo;
            default: return std::binary_search(set.begin(), set.end(), v);
        }
    }
    bool pass_real(double v) const noexcept { return v >= real_lo && v <= real_hi; }  // NaN: no
};
struct Filter {
    Column column;
    Op op = Op::Eq;
    std::vector<Value> values;  // one, or several for `in`
    Test test;
};

struct GroupKey {
    enum class By : std::uint8_t { Bucket, Symbol, Day, Column } by = By::Bucket;
    std::uint64_t width = 0;  // Bucket: ns
    Column column;            // Column
    std::string text;         // as written: "bucket:1m"
    std::string name() const { return by == By::Bucket ? "bucket" : text; }
};

enum class Fn : std::uint8_t { Plain, Count, Sum, Avg, Min, Max, First, Last, Stddev, Vwap, Twavg };
inline constexpr std::string_view kFnNames[] = {"",      "count", "sum",    "avg",  "min",  "max",
                                                "first", "last",  "stddev", "vwap", "twavg"};
struct Select {
    Fn fn = Fn::Plain;
    Column column;     // def is nullptr for "count" of rows and for "vwap"
    std::string name;  // of the output column
};
struct OrderBy {
    std::size_t output = 0;  // which output column: group keys first, then the selected ones
    bool descending = false;
};

struct Plan {
    TableId table = TableId::Trades;
    std::vector<std::string> days, symbols;           // sorted, no doubles
    std::uint64_t from = 0, to = 24 * 3600 * kNanos;  // from <= ts < to
    std::vector<Filter> where;
    std::vector<Column> asof;  // joined columns that were asked for; empty: no join
    std::vector<GroupKey> group_by;
    std::vector<Select> select;
    std::vector<OrderBy> order_by;
    std::uint64_t limit = 1'000;

    bool rows() const noexcept { return select.front().fn == Fn::Plain; }  // rows, not groups
    bool uses(Fn fn) const noexcept {
        return std::any_of(select.begin(), select.end(),
                           [&](const Select& s) { return s.fn == fn; });
    }
    std::string output_name(std::size_t i) const {
        return i < group_by.size() ? group_by[i].name() : select[i - group_by.size()].name;
    }
    std::size_t outputs() const noexcept { return group_by.size() + select.size(); }
};

namespace detail {

using nlohmann::json;

inline std::vector<std::string> strings(std::span<const std::string_view> names) {
    return {names.begin(), names.end()};
}
// A name from outside, cut short, for use in a message.
inline std::string shown(std::string_view s) {
    std::string out = "\"";
    for (const char c : s.substr(0, 40)) out += c >= ' ' && c < 127 ? c : '?';
    return out + (s.size() > 40 ? "...\"" : "\"");
}
inline std::string list_text(const std::vector<std::string>& names) {
    std::string out;
    for (std::size_t i = 0; i < names.size() && i < 30; ++i) out += (i ? ", " : "") + names[i];
    return names.size() > 30 ? out + ", ..." : out;
}
[[noreturn]] inline void unknown(const std::string& code, const std::string& what,
                                 std::string_view got, std::vector<std::string> choices) {
    throw Refusal(
        code,
        "There is no " + what + " " + shown(got) + ". Choose from: " + list_text(choices) + ".",
        choices);
}
[[noreturn]] inline void bad(const std::string& message, std::vector<std::string> choices = {}) {
    throw Refusal("bad_value", message, std::move(choices));
}

inline std::vector<std::string> column_names(TableId table, bool with_place = false) {
    std::vector<std::string> out;
    if (with_place) out = {"symbol", "day"};
    for (const ColumnDef& c : table_def(table).columns) out.emplace_back(c.name);
    return out;
}

// "10.25" dollars to 102500, or to the nearest whole unit below, with `exact`
// telling which. Dividing back is how a person would compare, so do that here.
inline std::int64_t floor_units(double v, std::int64_t scale, bool& exact) {
    const double s = static_cast<double>(scale);
    if (!std::isfinite(v) || std::abs(v * s) > 4e18) bad("A number in \"where\" is too large.");
    auto k = static_cast<std::int64_t>(std::floor(v * s));
    while (static_cast<double>(k) / s > v) --k;
    // Past 2^53 not every whole number has a double, and k is exact as it is.
    if (std::abs(v * s) < 9e15)
        while (static_cast<double>(k + 1) / s <= v) ++k;
    exact = static_cast<double>(k) / s == v;
    return k;
}

class Parser {
public:
    Parser(const Catalog& catalog, const Limits& limits) : catalog_(catalog), limits_(limits) {}

    Plan plan(const json& j) {
        only_keys(j, "the plan",
                  {"table", "day", "symbol", "from", "to", "where", "asof", "group_by", "select",
                   "order_by", "limit"});
        Plan p;
        table(need(j, "table"), p);
        p.days = names(need(j, "day"), "day", catalog_.days, limits_.days);
        p.symbols = names(need(j, "symbol"), "symbol", symbols_on(p.days), limits_.symbols);
        if (j.contains("from")) p.from = time_of(text(j["from"], "from"), "from");
        if (j.contains("to")) p.to = time_of(text(j["to"], "to"), "to");
        if (p.from >= p.to) bad("\"from\" must be before \"to\".");
        if (j.contains("asof")) asof(j["asof"], p);
        if (j.contains("where"))
            for (const json& f : array(j["where"], "where", limits_.conditions))
                p.where.push_back(filter(f, p));
        if (j.contains("group_by"))
            for (const json& g : array(j["group_by"], "group_by", limits_.groups))
                p.group_by.push_back(group_key(g, p));
        for (const json& s : array(need(j, "select"), "select", limits_.selects))
            p.select.push_back(select(s, p));
        check_select(p);
        if (j.contains("order_by"))
            for (const json& o : array(j["order_by"], "order_by", limits_.orders))
                p.order_by.push_back(order(o, p));
        p.limit = std::min<std::uint64_t>(p.limit, limits_.rows);
        if (j.contains("limit")) {
            const json& l = j["limit"];
            if (!l.is_number_integer() || l.get<double>() < 1 ||
                l.get<double>() > static_cast<double>(limits_.rows))
                bad("\"limit\" must be a whole number from 1 to " + std::to_string(limits_.rows) +
                    ".");
            p.limit = l.get<std::uint64_t>();
        }
        return p;
    }

private:
    static void only_keys(const json& j, const std::string& where, std::vector<std::string> keys) {
        if (!j.is_object()) throw Refusal("bad_type", where + " must be an object.");
        for (const auto& [key, value] : j.items())
            if (std::find(keys.begin(), keys.end(), key) == keys.end())
                unknown("unknown_key", "key in " + where + " called", key, keys);
    }
    static const json& need(const json& j, const char* key) {
        if (!j.contains(key))
            throw Refusal("missing_key", "The key \"" + std::string(key) + "\" is missing.");
        return j[key];
    }
    static const std::string& text(const json& j, const char* key) {
        if (!j.is_string()) throw Refusal("bad_type", "\"" + std::string(key) + "\" must be text.");
        return j.get_ref<const std::string&>();
    }
    static const json& array(const json& j, const char* key, std::size_t most) {
        if (!j.is_array())
            throw Refusal("bad_type", "\"" + std::string(key) + "\" must be a list.");
        if (j.size() > most)
            throw Refusal("too_many", "\"" + std::string(key) + "\" can have at most " +
                                          std::to_string(most) + " entries.");
        return j;
    }
    static std::uint64_t time_of(const std::string& s, const std::string& key) {
        std::uint64_t ns = 0;
        if (!parse_time(s, ns))
            bad("\"" + key + "\" must be a New York time such as \"09:30\" or \"15:59:59.5\".");
        return ns;
    }

    static void table(const json& j, Plan& p) {
        const std::string& name = text(j, "table");
        for (const TableDef& t : kTables)
            if (t.name == name) {
                p.table = t.id;
                return;
            }
        unknown("unknown_table", "table", name, {"events", "quotes", "trades"});
    }
    std::vector<std::string> symbols_on(const std::vector<std::string>& days) const {
        Catalog some;
        for (const std::string& d : days) some.symbols.emplace(d, catalog_.symbols.at(d));
        return some.all_symbols();
    }
    // One name, a list of names, or "all".
    static std::vector<std::string> names(const json& j, const char* key,
                                          const std::vector<std::string>& known, std::size_t most) {
        std::vector<std::string> out;
        const auto add = [&](const json& one) {
            const std::string& name = text(one, key);
            if (!std::binary_search(known.begin(), known.end(), name))
                unknown(std::string("unknown_") + key, key, name, known);
            out.push_back(name);
        };
        if (j.is_string() && j.get_ref<const std::string&>() == "all") {
            out = known;
        } else if (j.is_array()) {
            for (const json& one : array(j, key, most)) add(one);
        } else {
            add(j);
        }
        if (out.empty()) bad("\"" + std::string(key) + "\" is empty.");
        if (out.size() > most)
            throw Refusal("too_many", "At most " + std::to_string(most) + " of \"" +
                                          std::string(key) + "\" at once.");
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    static Column column(const std::string& name, const Plan& p) {
        if (name.starts_with("quote.")) {
            for (const Column& c : p.asof)
                if (c.name() == name) return c;
            if (p.asof.empty())
                throw Refusal("unknown_column",
                              "\"" + name.substr(0, 40) + "\" needs an \"asof\" join.",
                              column_names(p.table));
        } else if (const ColumnDef* d = find_column(table_def(p.table), name)) {
            return {d, false};
        }
        std::vector<std::string> ok = column_names(p.table);
        for (const Column& c : p.asof) ok.push_back(c.name());
        unknown("unknown_column", "column in " + std::string(table_def(p.table).name) + " called",
                name, ok);
    }
    static void asof(const json& j, Plan& p) {
        only_keys(j, "\"asof\"", {"table", "cols"});
        if (text(need(j, "table"), "table") != "quotes")
            unknown("unknown_table", "table to join called", text(j["table"], "table"), {"quotes"});
        for (const json& c : array(need(j, "cols"), "cols", std::size(kQuoteColumns))) {
            const std::string& name = text(c, "cols");
            const ColumnDef* d = find_column(table_def(TableId::Quotes), name);
            if (!d)
                unknown("unknown_column", "column in quotes called", name,
                        column_names(TableId::Quotes));
            if (std::find(p.asof.begin(), p.asof.end(), Column{d, true}) == p.asof.end())
                p.asof.push_back({d, true});
        }
        if (p.asof.empty()) bad("\"cols\" is empty.", column_names(TableId::Quotes));
    }

    // One value of a condition, in the column's own units. `exact` is false when
    // the number lies between two units; then the unit below comes back.
    static std::int64_t units(const json& j, const Column& c, bool& exact) {
        const ColumnDef& d = *c.def;
        exact = true;
        if (d.kind == Kind::Choice) {
            std::vector<std::string> ok;
            for (const ChoiceName& n : d.choices) ok.emplace_back(n.name);
            if (j.is_string())
                for (const ChoiceName& n : d.choices)
                    if (n.name == j.get_ref<const std::string&>()) return n.value;
            // Never dump() a list: it goes as deep into the stack as the list is nested.
            unknown("bad_value", "value of " + c.name(),
                    j.is_string()       ? text(j, "value")
                    : j.is_structured() ? "[...]"
                                        : j.dump(),
                    ok);
        }
        if (d.kind == Kind::Time && j.is_string())
            return static_cast<std::int64_t>(time_of(text(j, "value"), c.name()));
        if (!j.is_number())
            throw Refusal("bad_type",
                          c.name() + " is compared with a number" +
                              (d.kind == Kind::Time ? " or a time like \"10:00\"." : "."));
        if (j.is_number_integer() && d.scale == 1) {
            if (j.is_number_unsigned() && j.get<std::uint64_t>() > 9'000'000'000'000'000'000U)
                bad("A number in \"where\" is too large.");
            return std::max(j.get<std::int64_t>(), -9'000'000'000'000'000'000);
        }
        return floor_units(j.get<double>(), d.scale, exact);
    }
    static Test test_of(Op op, const Column& c, const std::vector<const json*>& values) {
        Test t;
        if (c.def->kind == Kind::Real) {
            if (op == Op::Ne || op == Op::In)
                bad(c.name() + " is a fraction, so it can only be compared with these.",
                    {"=", "<", "<=", ">", ">="});
            if (!values[0]->is_number())
                throw Refusal("bad_type", c.name() + " is compared with a number.");
            const double v = values[0]->get<double>(),
                         inf = std::numeric_limits<double>::infinity();
            if (op == Op::Eq) t.real_lo = t.real_hi = v;
            if (op == Op::Ge) t.real_lo = v;
            if (op == Op::Gt) t.real_lo = std::nextafter(v, inf);
            if (op == Op::Le) t.real_hi = v;
            if (op == Op::Lt) t.real_hi = std::nextafter(v, -inf);
            return t;
        }
        if (c.def->kind == Kind::Choice && op != Op::Eq && op != Op::Ne && op != Op::In)
            bad(c.name() + " is a name, so it can only be compared with these.", {"=", "!=", "in"});
        bool exact = true;
        const std::int64_t v = units(*values[0], c, exact);
        const auto nothing = [&] { t.lo = 1, t.hi = 0; };
        switch (op) {
            case Op::Eq: exact ? void(t.lo = t.hi = v) : nothing(); break;
            case Op::Ne:
                if (exact) t.is = Test::Is::NotEqual, t.lo = v;
                break;  // no value can equal it, so everything that is there passes
            case Op::Ge: t.lo = exact ? v : v + 1; break;
            case Op::Gt: t.lo = v + 1; break;
            case Op::Le: t.hi = v; break;
            case Op::Lt: t.hi = exact ? v - 1 : v; break;
            case Op::In:
                t.is = Test::Is::OneOf;
                for (const json* one : values)
                    if (const std::int64_t u = units(*one, c, exact); exact) t.set.push_back(u);
                std::sort(t.set.begin(), t.set.end());
                t.set.erase(std::unique(t.set.begin(), t.set.end()), t.set.end());
                break;
        }
        return t;
    }
    Filter filter(const json& j, const Plan& p) const {
        only_keys(j, "\"where\"", {"col", "op", "value"});
        Filter f;
        const std::string& name = text(need(j, "col"), "col");
        if (name == "symbol" || name == "day")
            bad("Choose the " + name + " with the key \"" + name +
                "\" of the plan, not in \"where\".");
        f.column = column(name, p);
        const std::string& op = text(need(j, "op"), "op");
        const auto at = std::find(std::begin(kOpNames), std::end(kOpNames), op);
        if (at == std::end(kOpNames)) unknown("unknown_op", "comparison", op, strings(kOpNames));
        f.op = static_cast<Op>(at - std::begin(kOpNames));
        const json& v = need(j, "value");
        std::vector<const json*> values;
        if (f.op == Op::In) {
            for (const json& one : array(v, "value", limits_.in_values)) values.push_back(&one);
            if (values.empty()) bad("The list after \"in\" is empty.");
        } else {
            values.push_back(&v);
        }
        f.test = test_of(f.op, f.column, values);
        for (const json* one : values) {
            if (one->is_string()) f.values.emplace_back(one->get<std::string>());
            else if (one->is_number_integer() && std::abs(one->get<double>()) < 9e18)
                f.values.emplace_back(one->get<std::int64_t>());
            else f.values.emplace_back(one->get<double>());
        }
        return f;
    }

    static GroupKey group_key(const json& j, const Plan& p) {
        GroupKey g;
        g.text = text(j, "group_by");
        if (g.text.starts_with("bucket:")) {
            g.width = width(g.text);
        } else if (g.text == "symbol") {
            g.by = GroupKey::By::Symbol;
        } else if (g.text == "day") {
            g.by = GroupKey::By::Day;
        } else {
            const ColumnDef* d = find_column(table_def(p.table), g.text);
            if (!d || d->kind != Kind::Choice) {
                std::vector<std::string> ok{"bucket:1m", "symbol", "day"};
                for (const ColumnDef& c : table_def(p.table).columns)
                    if (c.kind == Kind::Choice) ok.emplace_back(c.name);
                unknown(d ? "bad_group" : "unknown_column", "way to group called", g.text, ok);
            }
            g.by = GroupKey::By::Column, g.column = {d, false};
        }
        for (const GroupKey& other : p.group_by)
            if (other.name() == g.name()) bad("\"group_by\" has " + g.name() + " twice.");
        return g;
    }
    static std::uint64_t width(const std::string& s) {  // "bucket:5m"
        static constexpr std::pair<std::string_view, std::uint64_t> units[] = {
            {"ms", kNanos / 1000}, {"s", kNanos}, {"m", 60 * kNanos}, {"h", 3600 * kNanos}};
        const char *begin = s.data() + 7, *end = s.data() + s.size();
        std::uint32_t n = 0;
        const auto [rest, error] = std::from_chars(begin, end, n);
        if (error == std::errc{} && n > 0)
            for (const auto& [unit, ns] : units)
                if (std::string_view(rest, static_cast<std::size_t>(end - rest)) == unit &&
                    n <= 24 * 3600 * kNanos / ns)
                    return n * ns;
        bad("A bucket is a whole number and a unit, up to one day.",
            {"bucket:100ms", "bucket:1s", "bucket:1m", "bucket:1h"});
    }

    static Select select(const json& j, const Plan& p) {
        Select s;
        if (j.is_string()) return plain(j.get_ref<const std::string&>(), p);
        only_keys(j, "\"select\"", {"fn", "col", "as"});
        const std::string col = j.contains("col") ? text(j["col"], "col") : "";
        if (!j.contains("fn")) {
            s = plain(text(need(j, "col"), "col"), p);
        } else {
            const std::string& fn = text(j["fn"], "fn");
            const std::span<const std::string_view> all{std::begin(kFnNames) + 1,
                                                        std::end(kFnNames)};
            const auto at = std::find(all.begin(), all.end(), fn);
            if (at == all.end()) unknown("unknown_function", "function", fn, strings(all));
            s.fn = static_cast<Fn>(at - all.begin() + 1);
            s.name = fn;
            if (s.fn == Fn::Vwap) {
                if (p.table != TableId::Trades)
                    bad("vwap (average price weighted by shares) needs the table trades.",
                        {"trades"});
                if (!col.empty() && col != "price")
                    bad("vwap always uses price and qty.", {"price"});
            } else if (!col.empty()) {
                s.column = column(col, p);
                s.name += "_" + s.column.name();
            } else if (s.fn != Fn::Count) {
                throw Refusal("missing_key", fn + " needs a \"col\".", column_names(p.table));
            }
            check_kind(s, p);
        }
        if (j.contains("as")) s.name = alias(text(j["as"], "as"));
        return s;
    }
    static Select plain(const std::string& name, const Plan& p) {
        Select s;
        s.name = name;
        if (name == "symbol") s.column = {&kSymbolColumn, false};
        else if (name == "day") s.column = {&kDayColumn, false};
        else s.column = column(name, p);
        return s;
    }
    static void check_kind(const Select& s, const Plan& p) {
        if (s.fn == Fn::Twavg && p.table != TableId::Quotes)
            bad("twavg weighs a quote by how long it lasted, so it needs the table quotes.",
                {"quotes"});
        const bool adds =
            s.fn == Fn::Sum || s.fn == Fn::Avg || s.fn == Fn::Stddev || s.fn == Fn::Twavg;
        if (!adds) return;
        const auto can_add = [](const ColumnDef& d) {
            return d.kind == Kind::Money || d.kind == Kind::Shares || d.kind == Kind::Real;
        };
        if (can_add(*s.column.def)) return;
        std::vector<std::string> ok;
        for (const ColumnDef& c : table_def(p.table).columns)
            if (can_add(c)) ok.emplace_back(c.name);
        throw Refusal("bad_function",
                      std::string(kFnNames[static_cast<int>(s.fn)]) + " of " + s.column.name() +
                          " has no meaning. It works on: " + list_text(ok) + ".",
                      ok);
    }
    static std::string alias(const std::string& s) {
        const bool ok = !s.empty() && s.size() <= 64 && std::all_of(s.begin(), s.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '.';
        });
        if (!ok) bad("\"as\" may have up to 64 letters, digits, dots and underscores.");
        return s;
    }
    static void check_select(const Plan& p) {
        if (p.select.empty()) bad("\"select\" is empty.");
        for (const Select& s : p.select)
            if ((s.fn == Fn::Plain) != p.rows())
                bad("\"select\" mixes functions and plain columns. Put the plain ones in "
                    "\"group_by\".");
        if (p.rows() && !p.group_by.empty())
            bad("\"group_by\" needs functions in \"select\", such as count.");
        for (std::size_t i = 0; i < p.outputs(); ++i)
            for (std::size_t k = 0; k < i; ++k)
                if (p.output_name(i) == p.output_name(k))
                    bad("Two output columns are called " + shown(p.output_name(i)) +
                        ". Rename one with \"as\".");
    }
    static OrderBy order(const json& j, const Plan& p) {
        only_keys(j, "\"order_by\"", {"col", "dir"});
        const std::string& name = text(need(j, "col"), "col");
        OrderBy o;
        std::vector<std::string> ok;
        for (std::size_t i = 0; i < p.outputs(); ++i) ok.push_back(p.output_name(i));
        const auto at = std::find(ok.begin(), ok.end(), name);
        if (at == ok.end()) unknown("unknown_column", "output column called", name, ok);
        o.output = static_cast<std::size_t>(at - ok.begin());
        if (j.contains("dir")) {
            const std::string& dir = text(j["dir"], "dir");
            if (dir != "asc" && dir != "desc")
                unknown("bad_value", "direction", dir, {"asc", "desc"});
            o.descending = dir == "desc";
        }
        return o;
    }

    const Catalog& catalog_;
    const Limits& limits_;
};

}  // namespace detail

inline Plan parse_plan(const nlohmann::json& j, const Catalog& catalog, const Limits& limits = {}) {
    return detail::Parser(catalog, limits).plan(j);
}
inline Plan parse_plan_text(std::string_view text, const Catalog& catalog,
                            const Limits& limits = {}) {
    if (text.size() > limits.bytes)
        throw Refusal("too_large",
                      "The plan is longer than " + std::to_string(limits.bytes) + " bytes.");
    const auto j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded()) throw Refusal("bad_json", "This is not valid JSON.");
    return parse_plan(j, catalog, limits);
}

// The plan as it runs, with every default written out. parse_plan(to_json(p)) is p again.
inline nlohmann::json to_json(const Plan& p) {
    using nlohmann::json;
    const auto one_or_list = [](const std::vector<std::string>& v) {
        return v.size() == 1 ? json(v[0]) : json(v);
    };
    const auto time = [](std::uint64_t ns) {
        const bool whole = ns % kNanos == 0;
        return format_time(ns, !whole);
    };
    json j{{"table", table_def(p.table).name},
           {"day", one_or_list(p.days)},
           {"symbol", one_or_list(p.symbols)},
           {"from", time(p.from)},
           {"to", time(p.to)},
           {"where", json::array()},
           {"group_by", json::array()},
           {"select", json::array()},
           {"order_by", json::array()},
           {"limit", p.limit}};
    if (!p.asof.empty()) {
        json cols = json::array();
        for (const Column& c : p.asof) cols.push_back(c.def->name);
        j["asof"] = {{"table", "quotes"}, {"cols", std::move(cols)}};
    }
    for (const Filter& f : p.where) {
        json values = json::array();
        for (const Value& v : f.values) std::visit([&](const auto& x) { values.push_back(x); }, v);
        j["where"].push_back({{"col", f.column.name()},
                              {"op", kOpNames[static_cast<int>(f.op)]},
                              {"value", f.op == Op::In ? values : values[0]}});
    }
    for (const GroupKey& g : p.group_by) j["group_by"].push_back(g.text);
    for (const Select& s : p.select) {
        json one{{"as", s.name}};
        if (s.fn != Fn::Plain) one["fn"] = kFnNames[static_cast<int>(s.fn)];
        if (s.column.def) one["col"] = s.column.name();
        j["select"].push_back(std::move(one));
    }
    for (const OrderBy& o : p.order_by)
        j["order_by"].push_back(
            {{"col", p.output_name(o.output)}, {"dir", o.descending ? "desc" : "asc"}});
    return j;
}

}  // namespace qb::query
