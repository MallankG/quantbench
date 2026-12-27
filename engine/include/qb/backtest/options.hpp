#pragma once
// Command line options written as --name=value; everything else is a file name.
#include <cstdio>
#include <exception>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "qb/flow/day_source.hpp"

namespace qb::backtest {

class Options {
public:
    // `known` lists every option with its default. An unknown one is an error, so that a
    // typing mistake cannot quietly run something else.
    Options(int argc, char** argv, std::map<std::string, std::string> known)
        : values_(std::move(known)) {
        values_.emplace("final", "no");
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (!a.starts_with("--")) {
                files.push_back(a);
                continue;
            }
            const std::size_t eq = a.find('=');
            const std::string name = a.substr(2, eq == std::string::npos ? eq : eq - 2);
            if (eq == std::string::npos || !values_.contains(name)) {
                std::string all;
                for (const auto& [k, v] : values_) all += " --" + k + "=" + v;
                throw std::invalid_argument("bad option " + a + ". Options:" + all);
            }
            values_[name] = a.substr(eq + 1);
        }
        for (const std::string& f : files)
            if (is_test_day(f) && values_["final"] != "yes")
                throw std::runtime_error(f + " is a test day; only the run with --final=yes may open it");
    }
    const std::string& operator[](const std::string& name) const { return values_.at(name); }
    double number(const std::string& name) const {
        std::size_t used = 0;
        const std::string& s = values_.at(name);
        const double v = std::stod(s, &used);
        if (used != s.size()) throw std::invalid_argument("--" + name + " must be a number");
        return v;
    }
    std::size_t count(const std::string& name) const {
        const double v = number(name);
        if (v < 0 || v > 1e12) throw std::invalid_argument("--" + name + " is out of range");
        return static_cast<std::size_t>(v);
    }

    std::vector<std::string> files;

private:
    std::map<std::string, std::string> values_;
};

// main() for all tools here: one line for an error, not a crash.
template <class F>
int run_tool(F&& f) {
    try {
        f();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}

}  // namespace qb::backtest
