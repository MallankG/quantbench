#pragma once
// Loads some stocks of one day's ITCH file into memory, and writes results files.
#include <ctime>
#include <fstream>
#include <map>

#include "nlohmann/json.hpp"
#include "qb/commit.hpp"
#include "qb/ingest/itch_reader.hpp"

namespace qb::backtest {

using nlohmann::json;
using DayEvents = std::map<std::string, std::vector<Event>>;

// About 50 to 200 MB per busy stock and day.
inline DayEvents load_day(const std::string& path, const std::vector<std::string>& symbols) {
    const MappedFile file(path);
    file.will_read_in_order();
    DayEvents out;
    std::vector<std::vector<Event>*> by_locate(65536, nullptr);
    ItchDecoder decoder(
        [&](le::SymbolId s, const Event& e) {
            if (by_locate[s]) by_locate[s]->push_back(e);
        },
        [&](le::SymbolId s, const std::string& name) {
            if (std::find(symbols.begin(), symbols.end(), name) != symbols.end())
                by_locate[s] = &out[name];
        });
    if (decoder.buffer(file.data(), file.size()) != file.size() || decoder.counts().bad != 0)
        throw std::runtime_error(path + ": broken or cut off");
    for (const std::string& s : symbols)
        if (!out.contains(s)) throw std::runtime_error(path + ": no stock " + s);
    return out;
}

inline std::string day_of(const std::string& path) {  // ".../2025-12-08.itch" to "2025-12-08"
    const std::size_t slash = path.find_last_of('/');
    return path.substr(slash == std::string::npos ? 0 : slash + 1, 10);
}
inline std::vector<std::string> split(const std::string& s, char at = ',') {
    std::vector<std::string> out;
    for (std::size_t from = 0; from <= s.size();) {
        const std::size_t to = std::min(s.find(at, from), s.size());
        if (to > from) out.push_back(s.substr(from, to - from));
        from = to + 1;
    }
    return out;
}
inline std::string join(const std::vector<std::string>& v) {
    std::string out;
    for (const std::string& s : v) out += (out.empty() ? "" : " ") + s;
    return out;
}

// One line of a results file, as docs/CONTRACTS.md section 6 describes it.
struct ResultRow {
    std::string id, suite, name, metric, unit, better = "none";
    json published, reproduced, own;  // null when there is none
    std::string status = "done", why;
    std::string data, settings;
};
inline json number(double value, double error, const std::string& note) {
    const auto round = [](double x) { return std::round(x * 1e6) / 1e6; };
    json j{{"value", round(value)}, {"note", note}};
    j["error"] = std::isfinite(error) ? json(round(error)) : json(nullptr);
    return j;
}
inline json published(double value, const std::string& source, const std::string& url) {
    return {{"value", value}, {"error", nullptr}, {"source", source}, {"url", url}};
}
inline void write_file(const std::string& path, const json& j) {
    std::ofstream out(path);
    out << j.dump(1) << '\n';
    if (!out) throw std::runtime_error("cannot write " + path);
}
inline json to_json(const std::vector<ResultRow>& rows) {
    char date[11];
    const std::time_t now = std::time(nullptr);
    std::strftime(date, sizeof date, "%Y-%m-%d", std::gmtime(&now));
    json out = json::array();
    for (const ResultRow& r : rows)
        out.push_back({{"id", r.id},
                       {"suite", r.suite},
                       {"name", r.name},
                       {"metric", r.metric},
                       {"unit", r.unit},
                       {"better", r.better},
                       {"published", r.published},
                       {"reproduced", r.reproduced},
                       {"own", r.own},
                       {"status", r.status},
                       {"why", r.why},
                       {"run",
                        {{"machine",
                          "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux"},
                         {"data", r.data},
                         {"code", kCommit},
                         {"settings", r.settings},
                         {"date", date}}}});
    return out;
}

}  // namespace qb::backtest
