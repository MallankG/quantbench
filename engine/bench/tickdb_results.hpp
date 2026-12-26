#pragma once
// Writes measured numbers in the format of docs/CONTRACTS.md, section 6.
#include <algorithm>
#include <chrono>
#include <ctime>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"
#include "qb/commit.hpp"

namespace qb::bench {

class Results {
public:
    // `data` and `settings` are the same for a whole program run.
    Results(std::string suite, std::string data, std::string settings)
        : suite_(std::move(suite)), data_(std::move(data)), settings_(std::move(settings)) {}

    // One number of ours. `better`: higher, lower or none.
    nlohmann::json& add(const std::string& id, const std::string& name, const std::string& metric,
                        const std::string& unit, const std::string& better, double value,
                        const std::string& note = "") {
        char day[16];
        const std::time_t now = std::time(nullptr);
        std::strftime(day, sizeof day, "%Y-%m-%d", std::gmtime(&now));
        nlohmann::json own{{"value", value}, {"error", nullptr}};
        if (!note.empty()) own["note"] = note;
        list_.push_back({{"id", id}, {"suite", suite_}, {"name", name}, {"metric", metric},
                         {"unit", unit}, {"better", better}, {"published", nullptr},
                         {"reproduced", nullptr}, {"own", own}, {"status", "done"}, {"why", ""},
                         {"run", {{"machine", "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, "
                                              "15 GB RAM, Linux"},
                                  {"data", data_}, {"code", kCommit}, {"settings", settings_},
                                  {"date", day}}}});
        std::printf("%-34s %12.3f %s\n", id.c_str(), value, unit.c_str());
        std::fflush(stdout);
        return list_.back();
    }
    void save(const std::string& path) const {
        std::ofstream f(path);
        f << list_.dump(1) << "\n";
        if (!f.flush()) throw std::runtime_error("cannot write " + path);
    }

private:
    std::string suite_, data_, settings_;
    nlohmann::json list_ = nlohmann::json::array();
};

template <class F>
double seconds(F&& work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
// The fastest of several runs: on a shared machine, others can only slow us down.
template <class F>
double best_seconds(int runs, F&& work) {
    double best = seconds(work);
    for (int i = 1; i < runs; ++i) best = std::min(best, seconds(work));
    return best;
}
inline double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

}  // namespace qb::bench
