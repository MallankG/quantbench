#pragma once
// Implied volatility: which volatility makes the model give this market price?
// The price only rises with volatility, so there is at most one answer.
//
// Newton's method follows the slope (vega) and is very fast near the answer. Far
// from it the slope can be almost flat and the next guess wild. So we always keep
// a range that must hold the answer, and when Newton would leave it, or is getting
// there too slowly, we try the middle of the range instead.
#include <cstdio>
#include <string>
#include <vector>

#include "qb/pricer/grid.hpp"

namespace qb {

struct VolStep {
    double vol = 0, price = 0;
    const char* step = "";  // how we got to this vol: "start", "newton" or "bisect"
};
struct ImpliedVol {
    double vol = 0;
    std::vector<VolStep> iterations;
};

// What the option is worth if the stock moves without any randomness: the lowest
// price that makes sense. An American holder picks the best moment on that path.
inline double zero_vol_price(const OptionSpec& o) {
    const auto used_at = [&](double t) {
        return o.sign() * (o.spot * std::exp(-o.dividend * t) - o.strike * std::exp(-o.rate * t));
    };
    double best = std::max(used_at(o.years), 0.0);
    if (o.american()) {
        best = std::max(best, used_at(0));
        // Between the ends, the value can peak where interest and dividend balance.
        if (o.rate > 0 && o.dividend > 0 && o.rate != o.dividend) {
            const double t =
                std::log(o.rate * o.strike / (o.dividend * o.spot)) / (o.rate - o.dividend);
            if (t > 0 && t < o.years) best = std::max(best, used_at(t));
        }
    }
    return best;
}
// What it approaches as volatility grows without limit.
inline double highest_price(const OptionSpec& o) {
    const double wait = o.american() ? 0 : o.years;
    return o.type == OptionType::Call ? o.spot * std::exp(-o.dividend * wait)
                                      : o.strike * std::exp(-o.rate * wait);
}

// Where price as a function of volatility has its bend. From here Newton walks
// straight to the answer of a European option, without overshooting (Manaster and
// Koehler). At the money the bend is at zero, so use the usual rule of thumb there.
inline double first_vol_guess(const OptionSpec& o, double price) {
    const double forward = o.spot * std::exp((o.rate - o.dividend) * o.years);
    const double bend = std::sqrt(2 * std::abs(std::log(forward / o.strike)) / o.years);
    const double at_money = price / o.spot * std::sqrt(2 * std::numbers::pi / o.years);
    return std::clamp(std::max(bend, at_money), 0.01, 2.0);
}

// value(vol) must return {price, vega}. on_step(VolStep) sees every guess.
template <class Value, class OnStep>
double solve_vol(double target, double guess, double tolerance, Value&& value, OnStep&& on_step) {
    double low = kMinVol, high = kMaxVol, vol = guess, last_move = high - low;
    const char* how = "start";
    for (int i = 0; i < 100; ++i) {
        const auto [price, vega] = value(vol);
        on_step(VolStep{vol, price, how});
        const double miss = price - target;
        if (miss == 0) return vol;
        (miss > 0 ? high : low) = vol;
        double next = vol - miss / vega;
        // Newton must stay inside and at least halve the previous move.
        const bool good =
            vega > 0 && next > low && next < high && 2 * std::abs(next - vol) < last_move;
        if (!good) next = 0.5 * (low + high);
        how = good ? "newton" : "bisect";
        last_move = std::abs(next - vol);
        if (last_move <= tolerance * vol) return next;
        vol = next;
    }
    return vol;
}

// Checks the input, picks the model for the option's style, and searches.
template <class OnStep>
double find_vol(OptionSpec o, double price, OnStep&& on_step) {
    o.vol = 0.2;  // not used, but validate() looks at every field
    validate(o);
    const auto refuse = [&](bool low, const char* text, double bound) {
        char line[200];
        std::snprintf(line, sizeof line, "a price of %.6g is too %s: %s %.6g", price,
                      low ? "low" : "high", text, bound);
        throw PricerError(low ? "price_too_low" : "price_too_high", line);
    };
    const double lowest = zero_vol_price(o), highest = highest_price(o);
    if (!std::isfinite(price)) throw PricerError("bad_price", "price must be a number");
    if (price <= lowest)
        refuse(true, "with no volatility at all this option is still worth", lowest);
    if (price >= highest) refuse(false, "this option can never be worth", highest);

    struct Value {
        double price, vega;
    };
    const double guess = first_vol_guess(o, price);
    double vol = 0;
    if (o.american()) {
        const auto grid = [&](double v) {
            OptionSpec at = o;
            at.vol = v;
            return drift_rules(at) ? tree_price(at, 501).price
                                   : PriceGrid(at, {400, 100}).at(at.spot).price;
        };
        vol = solve_vol(
            price, guess, 1e-8,
            [&](double v) {
                const double h = 1e-3 * v;
                return Value{grid(v), (grid(v + h) - grid(v - h)) / (2 * h)};
            },
            on_step);
    } else {
        vol = solve_vol(
            price, guess, 1e-13,
            [&](double v) {
                OptionSpec at = o;
                at.vol = v;
                return Value{bs_price(at), bs_vega(at)};
            },
            on_step);
    }
    if (vol <= kMinVol * 1.0001) refuse(true, "it means a volatility below", kMinVol);
    if (vol >= kMaxVol * 0.9999) refuse(false, "it means a volatility above", kMaxVol);
    return vol;
}

inline ImpliedVol implied_vol(const OptionSpec& o, double price) {
    ImpliedVol r;
    r.vol = find_vol(o, price, [&](const VolStep& s) { r.iterations.push_back(s); });
    return r;
}

}  // namespace qb
