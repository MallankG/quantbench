#pragma once
// Finite differences: solve the Black-Scholes equation on a grid of stock prices
// and times, walking back from the end date.
//
//   change of value with time left = vol^2/2 * V_xx + drift * V_x - rate * V
//   where x = ln(stock) and drift = rate - dividend - vol^2/2
//
// - Prices: evenly spread in ln(stock), because prices move by percentages. An
//   earlier version spaced them in dollars and starved the low prices: at 200%
//   volatility it was off by dollars. More nodes sit near the strike, where the
//   payoff has its corner, and one sits exactly on it.
// - Times: small steps near the end date, where the early-use boundary moves fast.
//   Even steps would drop the method from second order to about 1.5.
// - Crank-Nicolson averages "now" and "next" and is second order, but it lets the
//   corner ring like a bell. Rannacher's fix: take the first steps fully implicit.
// - Early use: Brennan and Schwartz's direct solve. It eliminates from the side
//   where the holder waits, then substitutes from the side where the option is
//   used, taking the larger of "wait" and "use" at each node. This is exact when
//   the use region is one range at the deep end, which holds for plain puts with
//   rates of zero or more.
// - Calls: only puts are ever solved. The right to buy a stock for cash is also the
//   right to sell cash for stock, so a call is a put with the two swapped (McDonald
//   and Schroder). A put's value stays below the strike, while a call's grows with
//   the stock, and with it the errors made far away from today's price.
#include <array>
#include <vector>

#include "qb/pricer/tree.hpp"

namespace qb {

struct GridSize {
    int prices = 400;
    int times = 200;
    // 0 means an American option can be used at any moment. Any other number means
    // only at that many evenly spaced dates, the last one being the end date.
    int use_dates = 0;
};

class PriceGrid {
public:
    PriceGrid(const OptionSpec& o, GridSize size) : asked_(o), o_(o) {
        if (o.type == OptionType::Call) {
            o_.type = OptionType::Put;
            std::swap(o_.rate, o_.dividend);
        }
        size.prices = std::max(size.prices, 20);
        size.times = std::max(size.times, 4);
        place_nodes(size.prices);
        link_neighbours();
        if (o.american() && size.use_dates > 0) walk_dates(size.times, size.use_dates);
        else walk(size.times);
    }

    // One solve holds every stock price at once.
    PricePoint at(double spot) const {
        OptionSpec here = asked_;
        here.spot = spot;
        const double strike = o_.strike, use = here.payoff(spot);
        PricePoint r;
        if (asked_.type == OptionType::Put) {
            r = put_at(spot);
        } else {
            // call(spot) = spot / strike * put(strike^2 / spot), and its slopes follow
            // from the chain rule.
            const double y = strike * strike / spot;
            const PricePoint p = put_at(y);
            r.price = p.price * spot / strike;
            r.delta = (p.price - y * p.delta) / strike;
            r.gamma = p.gamma * y * y / (strike * spot);
        }
        if (o_.american() && use > 0 && r.price <= use * (1 + 1e-12))
            return {use, asked_.sign(), 0, 0};
        r.theta = theta_from_equation(here, r.price, r.delta, r.gamma);
        return r;
    }

private:
    PricePoint put_at(double spot) const {
        const double x0 = std::log(spot);
        const std::size_t n = x_.size();
        // Beyond the grid's ends nothing can surprise us any more.
        if (x0 >= x_[n - 1]) return {};
        if (x0 <= x_[0]) {
            const double now = o_.payoff(spot), wait = sure_value(spot, o_.years);
            if (o_.american() && now >= wait) return {now, -1, 0, 0};
            return {wait, -std::exp(-o_.dividend * o_.years), 0, 0};
        }
        std::size_t k = 0;  // the nearest node
        for (std::size_t i = 1; i < n; ++i)
            if (std::abs(x_[i] - x0) < std::abs(x_[k] - x0)) k = i;
        k = std::clamp<std::size_t>(k, 2, n - 3);

        // A curve of degree four through the five nearest nodes (Newton's form).
        std::array<double, 5> x, c;
        for (std::size_t i = 0; i < 5; ++i) {
            x[i] = x_[k - 2 + i];
            c[i] = value_[k - 2 + i];
        }
        for (std::size_t round = 1; round < 5; ++round)
            for (std::size_t i = 4; i >= round; --i)
                c[i] = (c[i] - c[i - 1]) / (x[i] - x[i - round]);
        PricePoint r;
        double slope = 0, bend = 0;  // bend is half the second derivative
        for (std::size_t i = 5; i-- > 0;) {
            const double t = x0 - x[i];
            bend = bend * t + slope;
            slope = slope * t + r.price;
            r.price = r.price * t + c[i];
        }
        r.delta = slope / spot;
        r.gamma = (2 * bend - slope) / (spot * spot);
        r.price = std::max(r.price, 0.0);  // the curve can dip a hair below
        return r;
    }

    // Node 0 is the deep end, where the stock is cheap and the put is surely used.
    void place_nodes(int count) {
        const double sd = o_.vol * std::sqrt(o_.years);
        const double trend = std::abs(o_.rate - o_.dividend) * o_.years;
        // From here the strike is 6.5 deviations away: a chance of about 1 in 10^10.
        // A factor of exp(100) is as good as endless, and still fits a double.
        const double reach = std::min(6.5 * sd + 0.5 * sd * sd + trend, 100.0);
        // x = ln(strike) + width * sinh(t), with t evenly spaced. Near the strike
        // sinh(t) is about t, so nodes are dense there. Far away they spread out.
        const double width = 0.5 * (sd + trend), end = std::asinh(reach / width);
        const double gap = 2 * end / (count - 1);
        const int below = (count - 1) / 2;  // nodes before the one on the strike
        for (int i = 0; i < count; ++i)
            x_.push_back(std::log(o_.strike) + width * std::sinh((i - below) * gap));
        for (const double x : x_) use_.push_back(o_.payoff(std::exp(x)));
        value_ = use_;
        rhs_.resize(x_.size());
        pivot_.resize(x_.size());
    }

    // What a surely used option is worth, `wait` years before it is used.
    double sure_value(double stock, double wait) const {
        return o_.strike * std::exp(-o_.rate * wait) - stock * std::exp(-o_.dividend * wait);
    }

    // The equation at node i becomes: in * V[i-1] - (in + out + rate) * V[i] + out * V[i+1].
    void link_neighbours() {
        in_.resize(x_.size());
        out_.resize(x_.size());
        const double drift = o_.rate - o_.dividend - 0.5 * o_.vol * o_.vol;
        for (std::size_t i = 1; i + 1 < x_.size(); ++i) {
            const double hi = x_[i] - x_[i - 1], ho = x_[i + 1] - x_[i], both = hi + ho;
            const double spread = o_.vol * o_.vol / both;
            in_[i] = spread / hi - drift / both;
            out_[i] = spread / ho + drift / both;
            // A negative weight makes the answer oscillate. It appears when the drift
            // crosses a whole gap before volatility matters. A one-sided slope, taken
            // from where the value comes from, is less exact but stays calm.
            if (in_[i] < 0) {
                in_[i] = spread / hi;
                out_[i] = spread / ho + drift / ho;
            } else if (out_[i] < 0) {
                in_[i] = spread / hi - drift / hi;
                out_[i] = spread / ho;
            }
        }
    }

    // Four steps, each cut in half and fully implicit, then Crank-Nicolson. The
    // usual advice is two, but our first steps are so short that they damp little:
    // with two, prices looked perfect while gamma at the strike was 4% wrong.
    void walk(int times) {
        double before = 0;
        for (int j = 1; j <= times; ++j) {
            const double part = static_cast<double>(j) / times, after = o_.years * part * part;
            const double used = o_.american() ? after : 0;
            if (j <= 4) {
                const double middle = 0.5 * (before + after);
                step(before, middle, 1.0, o_.american() ? middle : 0);
                step(middle, after, 1.0, used);
            } else {
                step(before, after, 0.5, used);
            }
            before = after;
        }
    }
    // Between two dates the option is a European one. On a date, take the larger
    // of "wait" and "use". That puts a new small corner in the values, so each
    // stretch starts with implicit steps again.
    void walk_dates(int times, int dates) {
        const int steps = std::max(times / dates, 3);
        for (int k = 0; k < dates; ++k) {
            const double from = o_.years * k / dates, length = o_.years / dates;
            double before = from;
            for (int j = 1; j <= steps; ++j) {
                const double part = static_cast<double>(j) / steps,
                             after = from + length * part * part;
                step(before, after, j <= 2 ? 1.0 : 0.5, from);
                before = after;
            }
            for (std::size_t i = 0; i < value_.size(); ++i)
                value_[i] = std::max(value_[i], use_[i]);
        }
    }

    // One step back in time. `before` and `after` are the time left at its two
    // ends. implicit = 1 is fully implicit, 0.5 is Crank-Nicolson. `used` is the
    // time left at the next moment the option can be used: `after` itself if that
    // is always.
    void step(double before, double after, double implicit, double used) {
        const double a = implicit * (after - before), e = (1 - implicit) * (after - before);
        const std::size_t n = x_.size();
        double* const v = value_.data();
        double* const b = rhs_.data();
        for (std::size_t i = 1; i + 1 < n; ++i)
            b[i] = v[i] +
                   e * (in_[i] * (v[i - 1] - v[i]) + out_[i] * (v[i + 1] - v[i]) - o_.rate * v[i]);

        // The far end is worth nothing. The deep end is a sure thing: the option
        // will be used, either at the next chance or on the end date.
        const double deep = std::exp(x_[0]);
        v[0] = std::max(sure_value(deep, after), sure_value(deep, after - used));
        v[n - 1] = 0;
        // Of the row just eliminated: 1 / diagonal, and its weight towards the deep end.
        double above = 0, above_in = 0;
        for (std::size_t i = n - 2; i > 0; --i) {
            const double w = a * out_[i] * above;
            const double inner = a * in_[i];
            above = 1 / (1 + a * (in_[i] + out_[i] + o_.rate) - w * above_in);
            above_in = inner;
            b[i] += w * b[i + 1];
            pivot_[i] = above;
        }
        const bool always = o_.american() && used == after;
        for (std::size_t i = 1; i + 1 < n; ++i) {
            const double wait = (b[i] + a * in_[i] * v[i - 1]) * pivot_[i];
            v[i] = always ? std::max(wait, use_[i]) : wait;
        }
    }

    OptionSpec asked_, o_;  // o_ is the put that is solved
    std::vector<double> x_, value_, use_, in_, out_, rhs_, pivot_;
};

// Second order means that halving both steps cuts the error by four, so
// fine + (fine - coarse) / 3 removes most of what is left (Richardson).
struct RefinedPrice {
    double price, error;  // the error is a guess: the size of the last correction
};
inline RefinedPrice refined_grid_price(const OptionSpec& o, GridSize fine) {
    const double f = PriceGrid(o, fine).at(o.spot).price;
    const double c =
        PriceGrid(o, {fine.prices / 2, fine.times / 2, fine.use_dates}).at(o.spot).price;
    return {f + (f - c) / 3, std::abs(f - c) / 3};
}

// Interest minus dividend moves the stock many deviations: 1% volatility and 30%
// interest, for example. The grid stands still while the corner in the payoff drifts
// across it, and smears it. The tree moves along, so it is the better choice there.
inline bool drift_rules(const OptionSpec& o) noexcept {
    return std::abs(o.rate - o.dividend) * o.years > 8 * o.vol * std::sqrt(o.years);
}

}  // namespace qb
