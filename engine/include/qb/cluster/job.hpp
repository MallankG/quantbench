#pragma once
// What a big run consists of: a plan becomes jobs, a job becomes an answer.
//
// A job is one backtest: one setting on one stock and day. It has a key, the fingerprint
// of its settings, its data and the code version. The same key always means the same
// answer, on any machine and in any run, so an answer can be stored under it.
#include <bit>
#include <fstream>
#include <map>
#include <set>

#include "le/demo/replay.hpp"
#include "qb/backtest/run.hpp"
#include "qb/commit.hpp"
#include "qb/common/portable_math.hpp"
#include "qb/flow/day_source.hpp"  // is_test_day
#include "qb/ingest/itch_reader.hpp"
#include "qb/tickdb/database.hpp"

namespace qb::cluster {

using nlohmann::json;

// Not against an attacker, only against mix-ups. Each step can be undone, so two inputs
// that differ in one place never get the same value.
class Fingerprint {
public:
    void add(std::uint64_t v) noexcept {
        h_ = (h_ ^ v) * 0x100000001b3ULL;
        h_ ^= h_ >> 29;
    }
    void add(double v) noexcept { add(std::bit_cast<std::uint64_t>(v)); }
    void add(const std::uint8_t* p, std::size_t n) noexcept {
        add(std::uint64_t{n});
        for (; n >= 8; p += 8, n -= 8) {
            std::uint64_t word;
            std::memcpy(&word, p, 8);
            add(word);
        }
        std::uint64_t rest = 0;
        if (n != 0) std::memcpy(&rest, p, n);
        add(rest);
    }
    void add(std::string_view s) noexcept {
        add(reinterpret_cast<const std::uint8_t*>(s.data()), s.size());
    }
    std::string text() const {
        char out[17];
        std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h_));
        return out;
    }

private:
    std::uint64_t h_ = 0xcbf29ce484222325ULL;
};
inline std::string fingerprint(std::string_view s) {
    Fingerprint f;
    f.add(s);
    return f.text();
}
inline std::string fingerprint_of_file(const std::string& path) {
    const MappedFile file(path);
    file.will_read_in_order();
    Fingerprint f;
    f.add(file.data(), file.size());
    return f.text();
}

struct Job {
    std::string key;   // the fingerprint of everything that decides the answer
    std::string data;  // the fingerprint of the stock and day
    json request;      // for BacktestRequest::from_json
};
inline Job make_job(const backtest::BacktestRequest& r, const std::string& data,
                    const std::string& version) {
    Job job{"", data, r.to_json()};
    job.key = fingerprint(job.request.dump() + '\n' + data + '\n' + version);
    return job;
}

// The part of a result that is kept and compared, always the same text for the same
// answer. The curve and the single fills would be 50 KB for each job, so they stay out.
// `hash` covers every order and every fill. Whoever wants to see one run in full starts
// qb_backtest with its settings.
template <class Scan>
std::string answer_of(const json& request, Scan&& scan) {
    const auto r = backtest::BacktestRequest::from_json(request);
    const json all = backtest::run_backtest(std::forward<Scan>(scan), r).to_json();
    return json{{"hash", all["hash"]}, {"events", all["events"]}, {"summary", all["summary"]}}
        .dump();
}

// ---------------------------------------------------------------------------

// Does this program on this machine calculate like the others? The commit alone cannot
// say that. The fingerprint covers the arithmetic itself, digit by digit, and three short
// backtests of a made-up day. Digits have to be looked at directly: most differences in
// the last one disappear when a price is rounded to a cent, and only a few change a run.
inline std::string arithmetic_probe() {
    Fingerprint f;
    double x = 0.7;
    for (int i = 0; i < 20'000; ++i) {
        x = 3.9 * x * (1 - x);  // one different digit changes all that follow
        f.add(x);
        f.add(portable::exp(-20 * x));
        f.add(portable::log(50 * x));
        f.add(portable::log1p(3 * x));
        f.add(std::sqrt(x));
    }
    const auto day = le::demo::make_day(1, 5);
    const std::vector<Event> events = events_of(day.data(), day.size(), "BOLT");
    for (const char* strategy : {"maker", "maker_ofi", "avellaneda_stoikov"}) {
        backtest::BacktestRequest r;
        r.strategy = strategy;
        r.to = "09:34";
        r.half_spread = 0.01;
        r.sigma = r.k = strategy[0] == 'a' ? 0.05 : 0;  // it has no time to learn them
        f.add(answer_of(r.to_json(), [&](auto&& on_event) {
            for (const Event& e : events) on_event(e);
        }));
    }
    return f.text();
}
// What must be equal before two machines may work on the same run.
inline std::string code_version() { return std::string(kCommit) + "/" + arithmetic_probe(); }

// ---------------------------------------------------------------------------

// A plan names stocks and days, and settings either one by one or as a grid:
//   {"days": ["2026-01-05"], "symbols": ["ACME"],       both may be left out: all
//    "settings": [{"strategy": "maker"}, ...]}
//   {"base": {"strategy": "maker"},
//    "grid": {"latency_us": [50, 100], "params": {"half_spread": [0.005, 0.01]}}}
inline std::vector<json> settings_of(const json& plan) {
    if (plan.contains("settings")) {
        if (!plan["settings"].is_array()) throw std::invalid_argument("plan: settings is no list");
        return plan["settings"].get<std::vector<json>>();
    }
    std::vector<json> out{plan.value("base", json::object())};
    const auto cross = [&out](const json& lists, bool params) {
        for (const auto& [name, values] : lists.items()) {
            if (name == "params" && !params) continue;
            if (!values.is_array() || values.empty())
                throw std::invalid_argument("plan: " + name + " needs a list of values");
            std::vector<json> more;
            for (const json& setting : out)
                for (const json& v : values) {
                    more.push_back(setting);
                    (params ? more.back()["params"] : more.back())[name] = v;
                }
            if (more.size() > 1'000'000) throw std::invalid_argument("plan: too many settings");
            out = std::move(more);
        }
    };
    const json grid = plan.value("grid", json::object());
    cross(grid, false);
    if (grid.contains("params")) cross(grid["params"], true);
    return out;
}

inline json load_plan(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open the plan " + path);
    return json::parse(file);
}

struct Dataset {  // one stock on one day
    std::string day, symbol, path, data;
    std::uint64_t events = 0;
};
struct Work {
    std::string version;
    std::vector<Dataset> datasets;
    std::vector<Job> jobs;                // all settings of the first dataset, then the next
    std::vector<std::size_t> dataset_of;  // for each job
};
inline Work make_work(const Database& db, const json& plan, const std::string& version) {
    if (!plan.is_object()) throw std::invalid_argument("the plan must be a JSON object");
    for (const auto& [name, unused] : plan.items())
        if (!std::set<std::string>{"days", "symbols", "settings", "base", "grid"}.contains(name))
            throw std::invalid_argument("plan: no field '" + name + "'");
    std::vector<backtest::BacktestRequest> settings;
    for (const json& s : settings_of(plan))
        settings.push_back(backtest::BacktestRequest::from_json(s));
    Work w;
    w.version = version;
    std::set<std::string> keys;
    const auto days =
        plan.contains("days") ? plan["days"].get<std::vector<std::string>>() : db.days();
    for (const std::string& day : days) {
        if (is_test_day(day))
            throw std::invalid_argument(day + " is a test day, and a sweep may not open it");
        const auto symbols = plan.contains("symbols")
                                 ? plan["symbols"].get<std::vector<std::string>>()
                                 : db.symbols(day);
        for (const std::string& symbol : symbols) {
            const Table& t = db.table(day, symbol, "events");
            w.datasets.push_back({day, symbol, t.path(), fingerprint_of_file(t.path()), t.rows()});
            for (backtest::BacktestRequest r : settings) {
                r.day = day, r.symbol = symbol;
                w.jobs.push_back(make_job(r, w.datasets.back().data, version));
                w.dataset_of.push_back(w.datasets.size() - 1);
                if (!keys.insert(w.jobs.back().key).second)
                    throw std::invalid_argument("plan: the same job twice: " +
                                                w.jobs.back().request.dump());
            }
        }
    }
    if (w.jobs.empty()) throw std::invalid_argument("the plan has no jobs");
    return w;
}

// The file at the end. Nothing about time or place is in it, so the same work gives the
// same bytes on one machine and on many. An answer that is missing has an "error".
inline json results_file(const Work& w, const std::map<std::string, std::string>& answers,
                         const std::map<std::string, std::string>& errors) {
    json rows = json::array();
    Fingerprint all;
    for (const Job& job : w.jobs) {
        json row{{"key", job.key}, {"data", job.data}, {"request", job.request}};
        if (const auto a = answers.find(job.key); a != answers.end()) {
            row["answer"] = json::parse(a->second);
            all.add(job.key + a->second);
        } else {
            const auto e = errors.find(job.key);
            row["error"] = e == errors.end() ? "no answer" : e->second;
        }
        rows.push_back(std::move(row));
    }
    return {{"version", w.version},
            {"jobs", w.jobs.size()},
            {"fingerprint", all.text()},
            {"results", std::move(rows)}};
}
// Appears in one step, so that nobody reads half of it.
inline void write_results(const std::string& path, const json& results) {
    const std::string part = path + ".part";
    {
        const Fd f = Fd::open(part, O_WRONLY | O_CREAT | O_TRUNC);
        const std::string text = results.dump(1) + "\n";
        write_all(f, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
        sync_file(f);
    }
    std::filesystem::rename(part, path);
}

// One stock and day in memory. Every backtest on it reads the same events.
inline std::vector<Event> load_events(const std::string& path) {
    const Table table(path);
    if (table.columns().size() != kEventColumns.size())
        throw std::runtime_error(path + ": not a table of events");
    std::vector<Event> out;
    out.reserve(table.rows());
    for (TableCursor c(table); !c.done(); c.next()) out.push_back(event_at(c.columns(), c.row()));
    return out;
}

}  // namespace qb::cluster
