#pragma once
// The Black-Scholes formula for options that can be used only on the end date.
//
//   price = sign * (spot * exp(-dividend * years) * N(sign * d1)
//                 - strike * exp(-rate * years)   * N(sign * d2))
//   d1 = (ln(spot / strike) + (rate - dividend + vol^2 / 2) * years) / (vol * sqrt(years))
//   d2 = d1 - vol * sqrt(years)
//
// N is the normal distribution's running total: the chance of a draw below x.
#include <numbers>

#include "qb/pricer/option.hpp"

namespace qb {

// erfc keeps its digits far out in the left tail, where 1 - N(-x) would lose them.
template <class T>
T norm_cdf(T x) {
    using std::erfc;
    return 0.5 * erfc(-x * (1 / std::numbers::sqrt2));
}
inline double norm_pdf(double x) noexcept {
    return std::exp(-0.5 * x * x) * std::numbers::inv_sqrtpi / std::numbers::sqrt2;
}

// A template, so that automatic differentiation can run the same formula.
template <class T>
T black_scholes(double sign, T spot, double strike, T rate, T dividend, T vol, T years) {
    using std::exp, std::log, std::sqrt;
    const T sd = vol * sqrt(years);
    const T d1 = (log(spot / strike) + (rate - dividend) * years) / sd + 0.5 * sd;
    return sign * (spot * exp(-dividend * years) * norm_cdf(sign * d1) -
                   strike * exp(-rate * years) * norm_cdf(sign * (d1 - sd)));
}

inline double bs_price(const OptionSpec& o) {
    if (o.years <= 0 || o.vol <= 0) {  // nothing random is left
        const double end = o.spot * std::exp((o.rate - o.dividend) * o.years);
        return std::exp(-o.rate * o.years) * o.payoff(end);
    }
    return black_scholes(o.sign(), o.spot, o.strike, o.rate, o.dividend, o.vol, o.years);
}

// Needs vol > 0 and years > 0.
inline Greeks bs_greeks(const OptionSpec& o) {
    const double s = o.sign(), root = std::sqrt(o.years), sd = o.vol * root;
    const double d1 =
        (std::log(o.spot / o.strike) + (o.rate - o.dividend) * o.years) / sd + 0.5 * sd;
    const double stock =
        o.spot * std::exp(-o.dividend * o.years);  // today's value of the stock leg
    const double cash = o.strike * std::exp(-o.rate * o.years);
    const double n1 = norm_cdf(s * d1), n2 = norm_cdf(s * (d1 - sd)), density = norm_pdf(d1);
    Greeks g;
    g.delta = s * std::exp(-o.dividend * o.years) * n1;
    g.gamma = std::exp(-o.dividend * o.years) * density / (o.spot * sd);
    g.vega = stock * density * root;
    g.theta =
        -stock * density * o.vol / (2 * root) + s * (o.dividend * stock * n1 - o.rate * cash * n2);
    return g;
}

// Vega alone, for code that searches for a volatility.
inline double bs_vega(const OptionSpec& o) {
    const double root = std::sqrt(o.years), sd = o.vol * root;
    const double d1 =
        (std::log(o.spot / o.strike) + (o.rate - o.dividend) * o.years) / sd + 0.5 * sd;
    return o.spot * std::exp(-o.dividend * o.years) * norm_pdf(d1) * root;
}

// Delta alone, for code that hedges at every step. Right at the end date the
// option is either stock or nothing, so delta is all or nothing too.
inline double bs_delta(const OptionSpec& o) {
    const double sd = o.vol * std::sqrt(o.years);
    if (!(sd > 0)) return o.payoff(o.spot) > 0 ? o.sign() : 0.0;
    const double d1 =
        (std::log(o.spot / o.strike) + (o.rate - o.dividend) * o.years) / sd + 0.5 * sd;
    return o.sign() * std::exp(-o.dividend * o.years) * norm_cdf(o.sign() * d1);
}

// The theta that the Black-Scholes equation demands, given the other numbers.
// It holds wherever the holder should wait.
inline double theta_from_equation(const OptionSpec& o, double price, double delta, double gamma) {
    return o.rate * price - (o.rate - o.dividend) * o.spot * delta -
           0.5 * o.vol * o.vol * o.spot * o.spot * gamma;
}

}  // namespace qb
