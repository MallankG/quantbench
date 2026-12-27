#pragma once
// /health, /schema, /query and /ask.
#include "qb/server/api.hpp"

namespace qb::server {

inline constexpr const char* kVersion = "1.0";

// The prepared questions: [{id, question, plan, note, refused}]. Every plan is checked
// now, so that a visitor never finds a broken one. `refused` marks a question that the
// data cannot answer: its plan must be refused, to show what a refusal looks like.
inline json load_questions(const std::string& path, const query::Catalog& catalog) {
    std::ifstream file(path);
    const json all = json::parse(file, nullptr, false);
    if (!all.is_array()) throw std::runtime_error(path + " is not a list of questions");
    json out = json::array();
    for (const json& q : all) try {
            out.push_back({{"id", q.at("id").get<std::string>()},
                           {"question", q.at("question").get<std::string>()},
                           {"plan", q.at("plan")},
                           {"note", q.value("note", "")},
                           {"refused", q.value("refused", false)}});
            bool refused = false;
            try {
                query::parse_plan(q.at("plan"), catalog);
            } catch (const query::Refusal&) {
                if (!q.value("refused", false)) throw;
                refused = true;
            }
            if (refused != q.value("refused", false))
                throw std::runtime_error("marked as refused, but the engine can run it");
        } catch (const std::exception& e) {
            throw std::runtime_error(path + ", question " + q.value("id", "without an id") + ": " +
                                     e.what());
        }
    return out;
}

inline void add_query_routes(Api& api, const std::string& commit) {
    const Service& s = api.service;
    api.get("/api/health", [&s, commit](const Params&) {
        const auto up = std::chrono::steady_clock::now() - s.started;
        return json{{"ok", true},
                    {"version", kVersion},
                    {"commit", commit},
                    {"data", "made-up"},
                    {"days", s.catalog.days},
                    {"symbols", s.catalog.all_symbols()},
                    {"uptime_s", std::chrono::duration_cast<std::chrono::seconds>(up).count()}};
    });
    api.get("/api/schema", [&s](const Params&) { return query::describe(s.catalog); });
    api.get("/api/ask", [&s](const Params&) { return s.questions; });
    api.post("/api/query", [&s](const json& body) {
        const query::Plan plan = query::parse_plan(body, s.catalog);
        return to_json(s.run(plan), plan);
    });
}

}  // namespace qb::server
