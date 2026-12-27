#pragma once
// One call that prices an option with every method that fits it, for the website
// and the command line. It checks its input and limits its work, so a public
// server can call it with whatever a visitor sends.
#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"
#include "qb/pricer/black_scholes.hpp"
#include "qb/pricer/grid.hpp"
#include "qb/pricer/implied_vol.hpp"
#include "qb/pricer/longstaff_schwartz.hpp"
#include "qb/pricer/monte_carlo.hpp"
#include "qb/pricer/tree.hpp"

namespace qb {

struct PriceSettings {
    int steps = 500;                // tree steps, and grid prices (with a quarter as many times)
    std::uint64_t paths = 100'000;  // simulated paths
    std::uint64_t seed = 1;
};
inline constexpr int kMaxSteps = 2'000;
inline constexpr std::uint64_t kMaxPaths = 1'000'000;
// Longstaff-Schwartz visits every path on every date. This is about a quarter of a
// second on one slow core.
inline constexpr std::uint64_t kMaxPathDates = 5'000'000;

struct MethodPrice {
    std::string name;
    double price = 0;
    // About how far off the price may be: 1.96 standard errors for simulations, the
    // change from half the steps for the tree and the grid. Empty where the method
    // answers a different question.
    std::optional<double> error;
    double micros = 0;  // time for the price at these settings, without vega and error checks
    Greeks greeks;
    std::string note;
};
struct PriceReport {
    std::vector<MethodPrice> methods;
    double reference = 0;  // the best answer we have: the formula, or a fine grid or tree
};

namespace detail {

template <class F>
auto timed(double& micros, F&& f) {
    const auto start = std::chrono::steady_clock::now();
    auto result = f();
    micros =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    return result;
}
// Vega for a method that has no direct way: move volatility a little both ways.
template <class F>
double nudged_vega(OptionSpec o, F&& price) {
    const double vol = o.vol, h = 0.01 * vol;
    o.vol = vol + h;
    const double up = price(o);
    o.vol = vol - h;
    return (up - price(o)) / (2 * h);
}

}  // namespace detail

inline MethodPrice price_formula(const OptionSpec& o) {
    MethodPrice m;
    m.name = "Black-Scholes formula";
    m.price = detail::timed(m.micros, [&] { return bs_price(o); });
    m.greeks = bs_greeks(o);
    if (o.american()) {
        m.note =
            "Prices the European version. It ignores the right to use the option early, so it is "
            "a lower limit here.";
    } else {
        m.error = 0;
        m.note = "Exact for this model.";
    }
    return m;
}

inline MethodPrice price_tree(const OptionSpec& o, int steps) {
    MethodPrice m;
    m.name = "Binomial tree";
    const auto p = detail::timed(m.micros, [&] { return tree_price(o, steps); });
    m.price = p.price;
    m.error = std::abs(p.price - tree_price(o, steps / 2).price);
    m.greeks = {p.delta, p.gamma, 0, p.theta};
    m.greeks.vega =
        detail::nudged_vega(o, [&](const OptionSpec& x) { return tree_price(x, steps).price; });
    m.note = "Leisen-Reimer tree with " + std::to_string(steps | 1) + " steps.";
    return m;
}

inline MethodPrice price_grid(const OptionSpec& o, int steps) {
    steps = std::max(steps, 40);  // the grid has a smallest size, and half of ours must differ
    const GridSize size{steps, steps / 4}, half{steps / 2, steps / 8};
    MethodPrice m;
    m.name = "Finite differences";
    const auto p = detail::timed(m.micros, [&] { return PriceGrid(o, size).at(o.spot); });
    m.price = p.price;
    m.error = std::abs(p.price - PriceGrid(o, half).at(o.spot).price);
    m.greeks = {p.delta, p.gamma, 0, p.theta};
    m.greeks.vega = detail::nudged_vega(
        o, [&](const OptionSpec& x) { return PriceGrid(x, size).at(x.spot).price; });
    m.note = "Grid of " + std::to_string(size.prices) + " prices by " + std::to_string(size.times) +
             " times. One solve prices every stock price on the grid.";
    return m;
}

// Paths that all pay nothing do not differ, but that is no proof of an exact zero.
inline void no_path_paid(MethodPrice& m) {
    m.error.reset();
    m.note += " No path paid anything, so all we know is that the price is very small.";
}

inline MethodPrice price_monte_carlo(const OptionSpec& o, std::uint64_t paths, std::uint64_t seed) {
    MethodPrice m;
    m.name = "Monte Carlo";
    const auto p = detail::timed(m.micros, [&] { return mc_european(o, paths, seed); });
    m.price = p.price;
    m.error = 1.96 * p.std_error;
    OptionSpec simulated = o;
    if (wild(o)) simulated.type = OptionType::Put;  // see wild()
    m.greeks = mc_greeks(simulated, 1, paths, seed).value;
    if (simulated.type != o.type) {  // the slopes of call_minus_put()
        const double stock = std::exp(-o.dividend * o.years);
        m.greeks.delta += stock;
        m.greeks.theta +=
            o.dividend * o.spot * stock - o.rate * o.strike * std::exp(-o.rate * o.years);
    }
    m.note = std::to_string(p.paths) +
             " random paths. The error shows where the true price lies about 95 times in 100.";
    if (p.price == 0) no_path_paid(m);
    return m;
}

inline MethodPrice price_longstaff_schwartz(const OptionSpec& o, std::uint64_t paths,
                                            std::uint64_t seed) {
    const int dates = std::clamp(static_cast<int>(std::lround(50 * o.years)), 10, 250);
    const std::uint64_t allowed =
        std::min(paths, kMaxPathDates / static_cast<std::uint64_t>(dates));
    MethodPrice m;
    m.name = "Longstaff-Schwartz";
    const auto p =
        detail::timed(m.micros, [&] { return longstaff_schwartz(o, allowed, dates, seed); });
    m.price = p.price;
    m.error = 1.96 * p.std_error;
    m.greeks = {p.delta, std::nan(""), p.vega, std::nan("")};
    m.note = std::to_string(p.paths) + " random paths" +
             (allowed < paths ? " (cut to limit the work)" : "") + ". The option can be used on " +
             std::to_string(dates) +
             " dates only, so the price is usually a little low. The error covers only the luck of "
             "the draw.";
    if (p.price == 0) no_path_paid(m);
    return m;
}

inline PriceReport price_all(const OptionSpec& o, const PriceSettings& s = {}) {
    validate(o);
    if (s.steps < 10 || s.steps > kMaxSteps)
        throw PricerError("bad_steps", "steps must be between 10 and " + std::to_string(kMaxSteps));
    if (s.paths < 1'000 || s.paths > kMaxPaths)
        throw PricerError("bad_paths",
                          "paths must be between 1,000 and " + std::to_string(kMaxPaths));
    PriceReport r;
    r.methods.push_back(price_formula(o));
    r.methods.push_back(price_tree(o, s.steps));
    r.methods.push_back(price_grid(o, s.steps));
    r.methods.push_back(o.american() ? price_longstaff_schwartz(o, s.paths, s.seed)
                                     : price_monte_carlo(o, s.paths, s.seed));
    r.reference = !o.american()    ? r.methods[0].price
                  : drift_rules(o) ? tree_price(o, 2'001).price
                                   : refined_grid_price(o, {1'200, 300}).price;
    return r;
}

// ---- JSON, in the shape of docs/CONTRACTS.md section 4

inline nlohmann::json number_or_null(double x) {
    return std::isfinite(x) ? nlohmann::json(x) : nlohmann::json(nullptr);
}
inline void to_json(nlohmann::json& j, const MethodPrice& m) {
    j = {{"name", m.name},
         {"price", m.price},
         {"error", m.error ? nlohmann::json(*m.error) : nlohmann::json(nullptr)},
         {"micros", m.micros},
         {"delta", number_or_null(m.greeks.delta)},
         {"gamma", number_or_null(m.greeks.gamma)},
         {"vega", number_or_null(m.greeks.vega)},
         {"theta", number_or_null(m.greeks.theta)},
         {"note", m.note}};
}
inline void to_json(nlohmann::json& j, const PriceReport& r) {
    j = {{"methods", r.methods}, {"reference", r.reference}};
}
inline void to_json(nlohmann::json& j, const VolStep& s) {
    j = {{"vol", s.vol}, {"price", s.price}, {"step", s.step}};
}
inline void to_json(nlohmann::json& j, const ImpliedVol& v) {
    j = {{"vol", v.vol}, {"iterations", v.iterations}};
}

namespace detail {

inline double read_number(const nlohmann::json& body, const char* name,
                          std::optional<double> fallback = {}) {
    const auto it = body.find(name);
    if (it == body.end()) {
        if (fallback) return *fallback;
        throw PricerError("missing_field", std::string(name) + " is missing");
    }
    if (!it->is_number()) throw PricerError("bad_field", std::string(name) + " must be a number");
    return it->get<double>();
}
inline bool read_choice(const nlohmann::json& body, const char* name, const char* yes,
                        const char* no) {
    const auto it = body.find(name);
    if (it != body.end() && it->is_string()) {
        if (it->get_ref<const std::string&>() == yes) return true;
        if (it->get_ref<const std::string&>() == no) return false;
    }
    throw PricerError("bad_field",
                      std::string(name) + " must be \"" + yes + "\" or \"" + no + "\"");
}
inline OptionSpec read_option(const nlohmann::json& body) {
    if (!body.is_object()) throw PricerError("bad_body", "send a JSON object");
    OptionSpec o;
    o.type = read_choice(body, "type", "call", "put") ? OptionType::Call : OptionType::Put;
    o.style = read_choice(body, "style", "american", "european") ? ExerciseStyle::American
                                                                 : ExerciseStyle::European;
    o.spot = read_number(body, "spot");
    o.strike = read_number(body, "strike");
    o.rate = read_number(body, "rate", 0);
    o.dividend = read_number(body, "dividend", 0);
    o.years = read_number(body, "years");
    return o;
}

}  // namespace detail

// The answers to POST /price and POST /implied-vol. A PricerError means status 400,
// with its code and what() as the error.
inline nlohmann::json answer_price(const nlohmann::json& body) {
    OptionSpec o = detail::read_option(body);
    o.vol = detail::read_number(body, "vol");
    PriceSettings s;
    // Checked as doubles first: turning a huge or broken number into an int is undefined.
    const double steps = detail::read_number(body, "steps", s.steps);
    const double paths = detail::read_number(body, "paths", static_cast<double>(s.paths));
    s.steps = steps >= 0 && steps <= 1e9 ? static_cast<int>(steps) : -1;
    s.paths = paths >= 0 && paths <= 1e9 ? static_cast<std::uint64_t>(paths) : 0;
    return price_all(o, s);
}
inline nlohmann::json answer_implied_vol(const nlohmann::json& body) {
    return implied_vol(detail::read_option(body), detail::read_number(body, "price"));
}

}  // namespace qb
