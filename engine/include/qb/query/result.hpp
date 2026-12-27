#pragma once
// An answer: named columns, rows of cells, and how much work it was.
#include <ostream>
#include <string>
#include <variant>
#include <vector>

#include "qb/query/plan.hpp"

namespace qb::query {

enum class CellType : std::uint8_t { Int, Real, Money, Time, Text };
inline constexpr std::string_view kCellTypes[] = {"int", "real", "money", "time", "text"};

using Cell = std::variant<std::monostate, std::int64_t, double, std::string>;  // monostate: missing

struct Stats {
    std::uint64_t rows_scanned = 0;  // rows the engine had to look at
    std::uint64_t rows_matched = 0;  // rows that passed all conditions
    std::uint64_t blocks_read = 0, blocks_skipped = 0;
    double micros = 0;
    unsigned threads = 1;
};
struct OutputColumn {
    std::string name;
    CellType type = CellType::Int;
    bool operator==(const OutputColumn&) const = default;
};
struct Result {
    std::vector<OutputColumn> columns;
    std::vector<std::vector<Cell>> rows;
    Stats stats;
    std::vector<std::string> notes;
};

inline CellType cell_type(const Select& s) noexcept {
    if (s.fn == Fn::Count) return CellType::Int;
    if (s.fn == Fn::Vwap) return CellType::Money;
    switch (s.column.def->kind) {
        case Kind::Money: return CellType::Money;
        case Kind::Real: return CellType::Real;
        case Kind::Time: return CellType::Time;
        case Kind::Choice:
        case Kind::Symbol:
        case Kind::Day: return CellType::Text;
        default: break;
    }
    const bool whole = s.fn != Fn::Avg && s.fn != Fn::Stddev && s.fn != Fn::Twavg;
    return whole ? CellType::Int : CellType::Real;
}
inline std::vector<OutputColumn> output_columns(const Plan& p) {
    std::vector<OutputColumn> out;
    for (const GroupKey& g : p.group_by)
        out.push_back({g.name(), g.by == GroupKey::By::Bucket ? CellType::Time : CellType::Text});
    for (const Select& s : p.select) out.push_back({s.name, cell_type(s)});
    return out;
}

// The regular session.
inline constexpr std::int64_t kSessionOpen = (9 * 60 + 30) * 60 * std::int64_t{kNanos};
inline constexpr std::int64_t kSessionClose = 16 * 3600 * std::int64_t{kNanos};

// Facts about the question itself that change what the answer means.
inline std::vector<std::string> plan_notes(const Plan& p) {
    std::vector<std::string> notes;
    const auto filters = [&](std::string_view name) {
        return std::any_of(p.where.begin(), p.where.end(), [&](const Filter& f) {
            return !f.column.joined && f.column.def->name == name;
        });
    };
    const auto selects = [&](std::string_view name, bool only_avg) {
        return std::any_of(p.select.begin(), p.select.end(), [&](const Select& s) {
            return s.column.def && s.column.def->name == name && (!only_avg || s.fn == Fn::Avg);
        });
    };
    const auto groups = [&](std::string_view name) {
        return std::any_of(p.group_by.begin(), p.group_by.end(),
                           [&](const GroupKey& g) { return g.text == name; });
    };
    if (p.table == TableId::Trades && !p.rows() && !filters("kind") && !filters("cross") &&
        !groups("kind") && !groups("cross") &&
        (selects("qty", false) || selects("notional", false) || p.uses(Fn::Vwap)))
        notes.push_back(
            "Auctions are included. To leave them out, add the condition kind != cross.");
    if (p.table == TableId::Quotes && (selects("spread", true) || selects("mid", true)))
        notes.push_back(
            "avg counts every quote once, however short it was. twavg weighs each quote by time.");
    if (p.uses(Fn::Twavg) && p.to > static_cast<std::uint64_t>(kSessionClose))
        notes.push_back("The last quote of the day counts until " + format_time(p.to) + ".");
    if (p.table == TableId::Events && (filters("side") || groups("side")) && !filters("type") &&
        !groups("type"))
        notes.push_back(
            "Only add and hidden events know their side. Every other event is counted as buy.");
    return notes;
}

// "09:30:00", with nanoseconds only when there are any.
inline std::string time_text(std::int64_t ns) {
    const auto t = static_cast<std::uint64_t>(ns);
    return format_time(t, t % kNanos != 0);
}

inline nlohmann::json to_json(const Result& r, const Plan& p) {
    using nlohmann::json;
    json columns = json::array(), rows = json::array();
    for (const OutputColumn& c : r.columns)
        columns.push_back({{"name", c.name}, {"type", kCellTypes[static_cast<int>(c.type)]}});
    for (const auto& row : r.rows) {
        json out = json::array();
        for (std::size_t c = 0; c < row.size(); ++c) {
            const Cell& cell = row[c];
            if (std::holds_alternative<std::monostate>(cell)) out.push_back(nullptr);
            else if (r.columns[c].type == CellType::Time)
                out.push_back(time_text(std::get<std::int64_t>(cell)));
            else if (const auto* i = std::get_if<std::int64_t>(&cell)) out.push_back(*i);
            else if (const auto* d = std::get_if<double>(&cell)) out.push_back(*d);
            else out.push_back(std::get<std::string>(cell));
        }
        rows.push_back(std::move(out));
    }
    const Stats& s = r.stats;
    return {{"columns", std::move(columns)},
            {"rows", std::move(rows)},
            {"stats",
             {{"rows_scanned", s.rows_scanned},
              {"rows_matched", s.rows_matched},
              {"blocks_read", s.blocks_read},
              {"blocks_skipped", s.blocks_skipped},
              {"micros", s.micros},
              {"threads", s.threads}}},
            {"plan", to_json(p)},
            {"notes", r.notes}};
}

// For a terminal.
inline void print_table(std::ostream& out, const Result& r) {
    std::vector<std::vector<std::string>> text{{}};
    for (const OutputColumn& c : r.columns) text[0].push_back(c.name);
    for (const auto& row : r.rows) {
        auto& line = text.emplace_back();
        for (std::size_t c = 0; c < row.size(); ++c) {
            char number[64];
            if (std::holds_alternative<std::monostate>(row[c])) line.emplace_back("-");
            else if (r.columns[c].type == CellType::Time)
                line.push_back(time_text(std::get<std::int64_t>(row[c])));
            else if (const auto* i = std::get_if<std::int64_t>(&row[c]))
                line.push_back(std::to_string(*i));
            else if (const auto* d = std::get_if<double>(&row[c]))
                std::snprintf(number, sizeof number, "%.10g", *d), line.emplace_back(number);
            else line.push_back(std::get<std::string>(row[c]));
        }
    }
    std::vector<std::size_t> width(r.columns.size());
    for (const auto& line : text)
        for (std::size_t c = 0; c < line.size(); ++c) width[c] = std::max(width[c], line[c].size());
    for (const auto& line : text) {
        for (std::size_t c = 0; c < line.size(); ++c)
            out << std::string(width[c] - line[c].size() + (c ? 2 : 0), ' ') << line[c];
        out << '\n';
    }
}

}  // namespace qb::query
