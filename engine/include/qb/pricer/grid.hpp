#pragma once
// Finite differences: solve the Black-Scholes equation on a grid of stock prices
// and times, walking back from the end date.
//
//   change of value with time left = vol^2/2 * S^2 * V_SS + (rate - dividend) * S * V_S - rate * V
//
// - Prices: many nodes near the strike, where the payoff has its corner, few far
//   away. One node sits exactly on the strike.
// - Times: small steps near the end date, where the early-use boundary moves fast.
//   Even steps would drop the method from second order to about 1.5.
// - Crank-Nicolson averages "now" and "next" and is second order, but it lets the
//   corner ring like a bell. Rannacher's fix: take the first steps fully implicit.
// - Early use: Brennan and Schwartz's direct solve. It eliminates from the side
//   where the holder waits, then substitutes from the side where the option is
//   used, taking the larger of "wait" and "use" at each node. This is exact when
//   the use region is one range at the deep end, which holds for plain puts and
//   calls with rates of zero or more.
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
    PriceGrid(const OptionSpec& o, GridSize size) : o_(o) {
        size.prices = std::max(size.prices, 20);
        size.times = std::max(size.times, 4);
        place_nodes(size.prices);
        link_neighbours();
        if (o.american() && size.use_dates > 0) walk_dates(size.times, size.use_dates);
        else walk(size.times);
    }

    // One solve holds every stock price at once. `spot` must be inside the grid.
    PricePoint at(double spot) const {
        OptionSpec here = o_;
        here.spot = spot;
        const std::size_t n = stock_.size();
        std::size_t k = 0;  // the nearest node
        for (std::size_t i = 1; i < n; ++i)
            if (std::abs(stock_[i] - spot) < std::abs(stock_[k] - spot)) k = i;
        k = std::clamp<std::size_t>(k, 2, n - 3);

        // A curve of degree four through the five nearest nodes (Newton's form).
        std::array<double, 5> x, c;
        for (std::size_t i = 0; i < 5; ++i) {
            x[i] = stock_[k - 2 + i];
            c[i] = value_[k - 2 + i];
        }
        for (std::size_t round = 1; round < 5; ++round)
            for (std::size_t i = 4; i >= round; --i)
                c[i] = (c[i] - c[i - 1]) / (x[i] - x[i - round]);
        PricePoint r;
        double bend = 0;  // half the second derivative
        for (std::size_t i = 5; i-- > 0;) {
            const double t = spot - x[i];
            bend = bend * t + r.delta;
            r.delta = r.delta * t + r.price;
            r.price = r.price * t + c[i];
        }
        r.gamma = 2 * bend;
        const double use = o_.payoff(spot);
        if (o_.american() && r.price <= use * (1 + 1e-12)) return {use, o_.sign(), 0, 0};
        r.theta = theta_from_equation(here, r.price, r.delta, r.gamma);
        return r;
    }

    std::size_t nodes() const noexcept { return stock_.size(); }

private:
    // Node 0 is the deep end, where the option is surely used: low prices for a
    // put, high prices for a call. So a put's grid goes up and a call's goes down,
    // and one solver serves both.
    void place_nodes(int count) {
        const double sd = o_.vol * std::sqrt(o_.years);
        const double drift = (o_.rate - o_.dividend) * o_.years;
        const double reach = 6.5 * sd + 0.5 * sd * sd + std::abs(drift);
        const double low = std::min(o_.strike * std::exp(-reach), 0.9 * o_.spot);
        const double high = std::max(o_.strike * std::exp(reach), 1.1 * o_.spot);
        // stock = strike + width * sinh(x), with x evenly spaced. Near the strike
        // sinh(x) is about x, so nodes are dense there. Far away they spread out.
        const double width = o_.strike * std::min(0.5 * (sd + std::abs(drift)), 1.0);
        const double first = std::asinh((low - o_.strike) / width);
        const double last = std::asinh((high - o_.strike) / width);
        const double gap = (last - first) / (count - 1);
        const int below = static_cast<int>(-first / gap);  // whole steps, so one node is the strike
        stock_.resize(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i)
            stock_[static_cast<std::size_t>(i)] = o_.strike + width * std::sinh((i - below) * gap);
        if (o_.type == OptionType::Call) std::reverse(stock_.begin(), stock_.end());
        value_.resize(stock_.size());
        for (std::size_t i = 0; i < stock_.size(); ++i) value_[i] = o_.payoff(stock_[i]);
        use_ = value_;
        rhs_.resize(stock_.size());
        pivot_.resize(stock_.size());
    }

    // The equation at node i becomes: in * V[i-1] - (in + out + rate) * V[i] + out * V[i+1].
    void link_neighbours() {
        in_.resize(stock_.size());
        out_.resize(stock_.size());
        for (std::size_t i = 1; i + 1 < stock_.size(); ++i) {
            // Both steps are negative in a call's grid. The signs cancel below.
            const double s = stock_[i], hi = s - stock_[i - 1], ho = stock_[i + 1] - s;
            const double spread = o_.vol * o_.vol * s * s / (hi + ho);
            const double drift = (o_.rate - o_.dividend) * s;
            in_[i] = spread / hi - drift / (hi + ho);
            out_[i] = spread / ho + drift / (hi + ho);
            // A negative weight makes the answer oscillate. It appears only where
            // nodes are far apart next to the volatility, and there the value is
            // nearly a straight line, so a one-sided slope is good enough.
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
        const std::size_t n = stock_.size();
        double* const v = value_.data();
        double* const b = rhs_.data();
        for (std::size_t i = 1; i + 1 < n; ++i)
            b[i] = v[i] +
                   e * (in_[i] * (v[i - 1] - v[i]) + out_[i] * (v[i + 1] - v[i]) - o_.rate * v[i]);

        // The far end is worth nothing. The deep end is a sure thing: the option
        // will be used, either at the next chance or on the end date.
        const auto sure = [&](double wait) {
            return o_.sign() * (stock_[0] * std::exp(-o_.dividend * wait) -
                                o_.strike * std::exp(-o_.rate * wait));
        };
        v[0] = std::max(sure(after), sure(after - used));
        v[n - 1] = 0;
        double above = 0,
               above_in = 0;  // the row just eliminated: 1 / diagonal, and its inner weight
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

    OptionSpec o_;
    std::vector<double> stock_, value_, use_, in_, out_, rhs_, pivot_;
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

}  // namespace qb
