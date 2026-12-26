#pragma once
// A database in memory with small blocks, so that a few hundred rows already
// cross many block borders, and a generator of random plans.
#include <random>

#include "qb/ingest/book_builder.hpp"
#include "qb/query/plan.hpp"
#include "qb/tickdb/schema.hpp"

namespace qb::query::util {

class MemoryTable {
public:
    struct BlockStats {
        std::int64_t min, max;
        std::uint32_t rows;
    };
    MemoryTable(std::vector<std::string> names, std::uint32_t block_rows)
        : names_(std::move(names)), values_(names_.size()), block_(block_rows) {}
    void add(std::span<const std::int64_t> row) {
        for (std::size_t c = 0; c < row.size(); ++c) values_[c].push_back(row[c]);
    }
    std::uint64_t rows() const { return values_[0].size(); }
    std::size_t blocks() const { return (values_[0].size() + block_ - 1) / block_; }
    int column(std::string_view name) const {
        const auto at = std::find(names_.begin(), names_.end(), name);
        return at == names_.end() ? -1 : static_cast<int>(at - names_.begin());
    }
    BlockStats stats(int column, std::size_t block) const {
        const auto v = part(column, block);
        const auto [lo, hi] = std::minmax_element(v.begin(), v.end());
        return {*lo, *hi, static_cast<std::uint32_t>(v.size())};
    }
    std::uint32_t decode(int column, std::size_t block, std::int64_t* out) const {
        const auto v = part(column, block);
        std::copy(v.begin(), v.end(), out);
        std::fill_n(out + v.size(), 64,
                    std::int64_t{-7});  // like the real one, writes past the end
        return static_cast<std::uint32_t>(v.size());
    }

private:
    std::span<const std::int64_t> part(int column, std::size_t block) const {
        const auto& v = values_[static_cast<std::size_t>(column)];
        const std::size_t at = block * block_;
        return {v.data() + at, std::min<std::size_t>(block_, v.size() - at)};
    }
    std::vector<std::string> names_;
    std::vector<std::vector<std::int64_t>> values_;
    std::uint32_t block_;
};

class MemoryDb {
public:
    explicit MemoryDb(std::uint32_t block_rows) : block_(block_rows) {}

    std::vector<std::string> days() const {
        std::vector<std::string> out;
        for (const auto& [day, stocks] : days_) out.push_back(day);
        return out;
    }
    std::vector<std::string> symbols(std::string_view day) const {
        std::vector<std::string> out;
        for (const auto& [symbol, tables] : days_.at(std::string(day))) out.push_back(symbol);
        return out;
    }
    const MemoryTable& table(std::string_view day, std::string_view symbol,
                             std::string_view table) const {
        return days_.at(std::string(day)).at(std::string(symbol)).at(std::string(table));
    }
    MemoryTable& make(const std::string& day, const std::string& symbol, const std::string& table) {
        auto& tables = days_[day][symbol];
        if (tables.empty())
            for (const TableDef& t : kTables) {
                std::vector<std::string> names;
                for (const ColumnDef& c : t.columns)
                    if (c.formula == Formula::None) names.emplace_back(c.name);
                tables.emplace(t.name, MemoryTable(names, block_));
            }
        return tables.at(table);
    }
    void add_events(const std::string& day, const std::string& symbol,
                    const std::vector<Event>& events) {
        auto &e = make(day, symbol, "events"), &q = make(day, symbol, "quotes"),
             &t = make(day, symbol, "trades");
        BookBuilder book(1U << 16);
        for (const Event& event : events) {
            e.add(to_row(event));
            book.apply(
                event, [&](const Quote& x) { q.add(to_row(x)); },
                [&](const Trade& x) { t.add(to_row(x)); });
        }
    }

private:
    std::uint32_t block_;
    std::map<std::string, std::map<std::string, std::map<std::string, MemoryTable>>> days_;
};

// Not a real market: many equal times, missing sides, crossed books, quotes
// with the same seq as a trade. Everything that is allowed, much more often.
inline MemoryDb random_db(std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    const auto below = [&](std::uint64_t n) { return static_cast<std::int64_t>(rng() % n); };
    MemoryDb db(static_cast<std::uint32_t>(1 + below(90)));
    const std::uint32_t most = below(4) == 0 ? 3000 : 300;  // sometimes more than one batch
    for (const std::string day : {"2030-01-07", "2030-01-08"}) {
        std::int64_t next_seq[3] = {1, 2, 3};  // seq never repeats between stocks
        const char* symbols[] = {"ACME", "BOLT", "CRUX"};
        for (std::size_t s = 0; s < 3; ++s) {
            if (day == "2030-01-08" && s == 2) continue;  // CRUX has one day only
            auto &e = db.make(day, symbols[s], "events"), &q = db.make(day, symbols[s], "quotes"),
                 &t = db.make(day, symbols[s], "trades");
            const std::int64_t rows = below(8) == 0 ? 0 : below(most);
            std::int64_t ts = 34'200'000'000'000 - below(20'000'000'000);
            const std::int64_t base = 10'000 * (5 + below(200));
            const auto price = [&] { return below(12) == 0 ? 0 : base + 100 * below(30); };
            for (std::int64_t i = 0; i < rows; ++i) {
                if (below(3) > 0) ts += below(200'000'000);
                const std::int64_t seq = next_seq[s] += 3 * (1 + below(4));
                const std::int64_t kind = below(10) + 1;
                e.add(EventRow{seq, ts, below(50) + 1, below(3), below(500), price(), kind,
                               below(2), below(2), "\0OCHTQP"[below(7)]});
                if (below(2))
                    q.add(QuoteRow{seq, ts, price(), price(), 100 * below(9), 100 * below(9)});
                if (below(3) == 0) {
                    const std::int64_t k = below(3);
                    t.add(TradeRow{seq, ts, 1 + below(900), base + 100 * below(30),
                                   k ? 0 : 2 * below(2) - 1, k, k == 2 ? "OCH"[below(3)] : 0});
                }
            }
        }
    }
    return db;
}

// A random plan that must be accepted, as JSON.
inline nlohmann::json random_plan(std::mt19937_64& rng, const Catalog& catalog) {
    using nlohmann::json;
    const auto below = [&](std::uint64_t n) { return static_cast<std::size_t>(rng() % n); };
    const auto pick = [&](const auto& list) -> decltype(auto) {
        return list[below(std::size(list))];
    };
    const TableDef& table = kTables[below(3)];
    json p{{"table", table.name}};
    const auto some = [&](const std::vector<std::string>& names) {
        if (below(4) == 0) return json("all");
        if (below(2)) return json(pick(names));
        json list = json::array();
        for (const std::string& n : names)
            if (below(2)) list.push_back(n);
        return list.empty() ? json(names[0]) : list;
    };
    p["day"] = below(3) ? json(catalog.days[0]) : some(catalog.days);
    const bool only_second =
        p["day"] == catalog.days[1] || p["day"] == json::array({catalog.days[1]});
    p["symbol"] = some(catalog.symbols.at(catalog.days[only_second]));
    const auto time = [&](std::uint64_t base) {
        return format_time(base + rng() % (40 * kNanos), below(2) == 0);
    };
    if (below(2)) p["from"] = time(34'170 * kNanos);
    if (below(2)) p["to"] = time(34'211 * kNanos);

    // A joined column has the prefix "quote.".
    std::vector<std::pair<std::string, const ColumnDef*>> columns;
    for (const ColumnDef& c : table.columns) columns.emplace_back(c.name, &c);
    if (below(3) == 0) {
        json cols = json::array();
        for (const ColumnDef& c : kQuoteColumns)
            if (below(2))
                cols.push_back(c.name), columns.emplace_back("quote." + std::string(c.name), &c);
        if (!cols.empty()) p["asof"] = {{"table", "quotes"}, {"cols", cols}};
    }
    const auto number = [&](const ColumnDef& c) -> json {
        switch (c.kind) {
            case Kind::Money:
                if (c.formula == Formula::Spread)
                    return static_cast<double>(below(60)) / 100.0 - 0.3;
                if (c.formula == Formula::Notional) return static_cast<double>(below(50'000));
                return static_cast<double>(below(20'500)) / 100.0 + (below(3) ? 0 : 0.005);
            case Kind::Real: return static_cast<double>(below(21)) / 10.0 - 1.0;
            case Kind::Time: return time(34'180 * kNanos);
            case Kind::Choice: return pick(c.choices).name;
            case Kind::Shares:
                return below(5) ? json(below(900)) : json(static_cast<double>(below(900)) + 0.5);
            default: return below(400);
        }
    };
    for (std::size_t i = below(4); i > 0; --i) {
        const auto& [name, c] = pick(columns);
        const char* order[] = {"=", "<", "<=", ">", ">="};
        const char* names[] = {"=", "!=", "in"};
        const char* all[] = {"=", "!=", "<", "<=", ">", ">=", "in"};
        const std::string op = c->kind == Kind::Real     ? pick(order)
                               : c->kind == Kind::Choice ? pick(names)
                                                         : pick(all);
        json value = number(*c);
        if (op == "in") {
            value = json::array({value});
            for (std::size_t k = below(6); k > 0; --k) value.push_back(number(*c));
        }
        p["where"].push_back({{"col", name}, {"op", op}, {"value", value}});
    }

    std::vector<std::string> outputs;
    if (below(4) == 0) {  // plain rows
        json select = json::array();
        for (const auto& [name, c] : columns)
            if (below(3) == 0) select.push_back(name), outputs.push_back(name);
        for (const char* name : {"symbol", "day"})
            if (select.empty() || below(3) == 0) select.push_back(name), outputs.push_back(name);
        p["select"] = select;
    } else {
        const char* buckets[] = {"bucket:1s", "bucket:250ms", "bucket:3s", "bucket:1m",
                                 "bucket:2h"};
        if (below(2)) p["group_by"].push_back(pick(buckets)), outputs.push_back("bucket");
        if (below(3) == 0) p["group_by"].push_back("symbol"), outputs.push_back("symbol");
        if (below(3) == 0) p["group_by"].push_back("day"), outputs.push_back("day");
        for (const ColumnDef& c : table.columns)
            if (c.kind == Kind::Choice && below(4) == 0 && p["group_by"].size() < 4)
                p["group_by"].push_back(c.name), outputs.emplace_back(c.name);
        for (std::size_t i = 1 + below(5); i > 0; --i) {
            const std::string as = "f" + std::to_string(i);
            const auto& [name, c] = pick(columns);
            const bool adds =
                c->kind == Kind::Money || c->kind == Kind::Shares || c->kind == Kind::Real;
            const char* always[] = {"count", "min", "max", "first", "last"};
            const char* sums[] = {"sum", "avg", "stddev", "min", "max", "first", "last", "count"};
            json s{{"fn", adds ? pick(sums) : pick(always)}, {"col", name}, {"as", as}};
            if (adds && table.id == TableId::Quotes && below(3) == 0) s["fn"] = "twavg";
            if (table.id == TableId::Trades && below(5) == 0) s = {{"fn", "vwap"}, {"as", as}};
            if (below(6) == 0) s = {{"fn", "count"}, {"as", as}};
            p["select"].push_back(s);
            outputs.push_back(as);
        }
    }
    for (std::size_t i = below(3); i > 0; --i)
        p["order_by"].push_back({{"col", pick(outputs)}, {"dir", below(2) ? "asc" : "desc"}});
    if (below(2)) p["limit"] = 1 + below(40);
    return p;
}

}  // namespace qb::query::util
