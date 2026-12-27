#pragma once
// Binomial trees: let the price go up or down in small steps, then work back
// from the end date. At each point an American option is worth the larger of
// "use it now" and "wait".
//
// CRR (Cox, Ross, Rubinstein) picks up = exp(vol * sqrt(dt)). Its error jumps
// between odd and even step counts, because the strike falls differently between
// the last nodes. Leisen-Reimer bends the tree so that the strike always sits in
// the middle of the last row. For European options that turns an error of about
// 1/steps into about 1/steps^2.
#include <algorithm>
#include <limits>
#include <vector>

#include "qb/pricer/black_scholes.hpp"

namespace qb {

enum class TreeKind { Crr, LeisenReimer };

struct PricePoint {
    double price = 0, delta = 0, gamma = 0, theta = 0;
};

namespace detail {

struct TreeMoves {
    double up, down;      // price factors for one step
    double p_up, p_down;  // their chances in a world where the stock earns the interest rate
};

inline TreeMoves crr_moves(const OptionSpec& o, int steps) {
    const double dt = o.years / steps, up = std::exp(o.vol * std::sqrt(dt)), down = 1 / up;
    const double p = (std::exp((o.rate - o.dividend) * dt) - down) / (up - down);
    if (!(p > 0 && p < 1))
        throw PricerError(
            "too_few_steps",
            "this tree needs more steps: the drift is bigger than one up or down move");
    return {up, down, p, 1 - p};
}

// Peizer and Pratt's formula: the coin chance p for which "more than half of n
// tosses are heads" happens with chance N(z). Written so that small results keep
// their digits.
inline double peizer_pratt(double z, int n) {
    const double a = z / (n + 1.0 / 3 + 0.1 / (n + 1));
    const double e = std::exp(-a * a * (n + 1.0 / 6));
    const double tail = 0.5 * e / (1 + std::sqrt(1 - e));
    return z > 0 ? 1 - tail : tail;
}

inline TreeMoves leisen_reimer_moves(const OptionSpec& o, int steps) {
    const double sd = o.vol * std::sqrt(o.years);
    const double mid = (std::log(o.spot / o.strike) + (o.rate - o.dividend) * o.years) / sd;
    // Beyond 25 deviations the option's fate is certain. Without the clamp the
    // chances would underflow to zero and divide by it.
    const double d1 = std::clamp(mid + 0.5 * sd, -25.0, 25.0);
    const double d2 = std::clamp(mid - 0.5 * sd, -25.0, 25.0);
    const double grow = std::exp((o.rate - o.dividend) * o.years / steps);
    const double p = peizer_pratt(d2, steps), q = peizer_pratt(-d2, steps);
    return {grow * peizer_pratt(d1, steps) / p, grow * peizer_pratt(-d1, steps) / q, p, q};
}

}  // namespace detail

// Memory grows with steps, not steps^2: one row is overwritten as we walk back.
inline PricePoint tree_price(const OptionSpec& o, int steps,
                             TreeKind kind = TreeKind::LeisenReimer) {
    steps = std::max(steps, 3);
    if (kind == TreeKind::LeisenReimer) steps |= 1;  // the formula needs an odd number
    const auto m =
        kind == TreeKind::Crr ? detail::crr_moves(o, steps) : detail::leisen_reimer_moves(o, steps);
    const double discount = std::exp(-o.rate * o.years / steps);
    const double up = discount * m.p_up, down = discount * m.p_down;
    const double sign = o.sign(), strike = o.strike;
    // American: never worth less than using it now. European: no such floor.
    const double floor_on = o.american() ? 1.0 : 0.0;

    const auto n = static_cast<std::size_t>(steps);
    std::vector<double> stock(n + 1), value(n + 1);
    for (std::size_t j = 0; j <= n; ++j) {  // j = number of up moves
        stock[j] = o.spot * std::pow(m.up, static_cast<double>(j)) *
                   std::pow(m.down, static_cast<double>(n - j));
        value[j] = o.payoff(stock[j]);
    }
    double* const s = stock.data();
    double* const v = value.data();
    const double undo_down = 1 / m.down;
    const auto step_back = [&](std::size_t level) {
        for (std::size_t j = 0; j <= level; ++j) {
            s[j] *= undo_down;
            const double wait = up * v[j + 1] + down * v[j];
            const double use = floor_on * sign * (s[j] - strike);
            v[j] = wait > use ? wait : use;
        }
    };
    for (std::size_t level = n; level-- > 2;) step_back(level);

    // Two steps in there are three nodes. A parabola through them, read at
    // today's price, gives delta and gamma without pricing again.
    // Many deviations from the strike the nodes fall together, and slopes between them are
    // only rounding noise. Nothing is random any more, so the formula knows the slope.
    const bool certain = !(std::min(s[1] - s[0], s[2] - s[1]) > 1e-9 * s[1]);
    const double a = (v[1] - v[0]) / (s[1] - s[0]), b = (v[2] - v[1]) / (s[2] - s[1]);
    PricePoint r;
    const double bend = (b - a) / (s[2] - s[0]);
    r.gamma = 2 * bend;
    r.delta = a + bend * (2 * o.spot - s[0] - s[1]);
    if (certain) r.gamma = 0, r.delta = bs_delta(o);
    step_back(1);
    step_back(0);
    r.price = v[0];
    const double use_now = o.payoff(o.spot);
    if (o.american() && use_now > 0 && r.price <= use_now) {  // using it now is best
        return {r.price, sign, 0, 0};
    }
    r.theta = theta_from_equation(o, r.price, r.delta, r.gamma);
    return r;
}

}  // namespace qb
