#pragma once
// The dictionary in schema.hpp as JSON, for people and for programs that write plans.
#include "qb/query/plan.hpp"

namespace qb::query {

inline nlohmann::json describe(const Catalog& catalog) {
    using nlohmann::json;
    json tables = json::array();
    for (const TableDef& t : kTables) {
        json columns = json::array();
        for (const ColumnDef& c : t.columns) {
            json one{{"name", c.name},
                     {"unit", c.unit},
                     {"text", c.text},
                     {"computed", c.formula != Formula::None},
                     {"group_by", c.kind == Kind::Choice}};
            for (const ChoiceName& n : c.choices) one["values"].push_back(n.name);
            columns.push_back(std::move(one));
        }
        tables.push_back({{"name", t.name}, {"text", t.text}, {"columns", std::move(columns)}});
    }
    return {
        {"tables", std::move(tables)},
        {"days", catalog.days},
        {"symbols", catalog.all_symbols()},
        {"functions", std::vector<std::string_view>(std::begin(kFnNames) + 1, std::end(kFnNames))},
        {"operators", kOpNames},
        {"notes",
         {"Times are New York time. from is included, to is not.",
          "Prices are those of Nasdaq only. Other exchanges trade the same stocks.",
          "Volume counts the opening and closing auctions unless you filter with kind != cross.",
          "A missing value never matches a condition and is never counted or averaged.",
          "avg of a quote column counts each quote once. twavg weighs it by how long it lasted."}}};
}

inline nlohmann::json to_json(const Refusal& e) {
    nlohmann::json j{{"error", {{"code", e.code}, {"message", e.what()}}}};
    if (!e.choices.empty()) j["error"]["choices"] = e.choices;
    return j;
}

}  // namespace qb::query
