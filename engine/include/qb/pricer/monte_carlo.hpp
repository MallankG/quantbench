#pragma once
// Monte Carlo: draw many random price paths, average what the option pays.
// The error falls with the square root of the number of paths, so the tricks that
// matter are the ones that make each path say more:
// - Antithetic pairs: use each random draw twice, once with its sign flipped. The
//   luck of one path partly cancels the luck of the other.
// - Control variate: simulate a second thing whose exact average is known, see how
//   far off the simulation is on that, and correct the answer by the same luck.
#include <cstdint>
#include <vector>

#include "qb/pricer/autodiff.hpp"
#include "qb/pricer/black_scholes.hpp"
#include "qb/pricer/random.hpp"

namespace qb {

struct McPrice {
    double price = 0;
    double std_error = 0;  // the answer is within 1.96 of these about 95% of the time
    std::uint64_t paths = 0;
};

// The average of y, corrected with a control x whose true average is zero.
class ControlledMean {
public:
    void add(double y, double x = 0) noexcept {
        n_ += 1;
        // Welford's update: keeps its digits where a plain sum of squares would not.
        const double dy = y - y_mean_, dx = x - x_mean_;
        y_mean_ += dy / n_;
        x_mean_ += dx / n_;
        yy_ += dy * (y - y_mean_);
        xx_ += dx * (x - x_mean_);
        xy_ += dx * (y - y_mean_);
    }
    double mean() const noexcept { return y_mean_ - weight() * x_mean_; }
    double std_error() const noexcept {
        const double left = yy_ - weight() * xy_;  // the spread that the control does not explain
        return std::sqrt(std::fmax(left, 0.0) / (n_ - 1) / n_);
    }

private:
    double weight() const noexcept { return xx_ > 0 ? xy_ / xx_ : 0; }
    double n_ = 0, y_mean_ = 0, x_mean_ = 0, yy_ = 0, xx_ = 0, xy_ = 0;
};

// Beyond this many deviations a few very rare paths carry most of the stock's average.
// A simulation misses them and cannot know it, so its error would be a lie. A put is safe:
// it never pays more than the strike.
inline bool wild(const OptionSpec& o) noexcept { return o.vol * std::sqrt(o.years) > 2.5; }
// call - put, an exact rule for European options.
inline double call_minus_put(const OptionSpec& o) noexcept {
    return o.spot * std::exp(-o.dividend * o.years) - o.strike * std::exp(-o.rate * o.years);
}

// A European option. The control is the stock itself: its average is known.
inline McPrice mc_european(const OptionSpec& o, std::uint64_t paths, std::uint64_t seed,
                           bool control = true) {
    if (control && wild(o)) {
        OptionSpec put = o;
        put.type = OptionType::Put;
        McPrice p = mc_european(put, paths, seed, false);
        if (o.type == OptionType::Call) p.price += call_minus_put(o);
        return p;
    }
    const std::uint64_t pairs = std::max<std::uint64_t>(paths / 2, 2);
    const double sd = o.vol * std::sqrt(o.years);
    const double mean = o.spot * std::exp((o.rate - o.dividend) * o.years);
    const double middle = mean * std::exp(-0.5 * sd * sd), discount = std::exp(-o.rate * o.years);
    Random random(seed);
    ControlledMean sum;
    for (std::uint64_t i = 0; i < pairs; ++i) {
        const double move = std::exp(sd * random.normal());
        const double a = middle * move, b = middle / move;
        sum.add(0.5 * (o.payoff(a) + o.payoff(b)), control ? 0.5 * (a + b) - mean : 0);
    }
    return {discount * sum.mean(), discount * sum.std_error(), 2 * pairs};
}

// ---- Asian options: the payoff uses the average price over `dates` evenly spaced
// moments, the last one being the end date. The whole path matters.

// If the average is geometric (multiply, then take the root), its logarithm is a
// sum of normal draws, so there is an exact price.
inline double geometric_asian_price(const OptionSpec& o, int dates) {
    const double n = dates, mean_time = o.years * (n + 1) / (2 * n);
    const double sd = o.vol * std::sqrt(o.years * (n + 1) * (2 * n + 1) / (6 * n * n));
    const double forward =
        o.spot * std::exp((o.rate - o.dividend - 0.5 * o.vol * o.vol) * mean_time + 0.5 * sd * sd);
    const double d1 = std::log(forward / o.strike) / sd + 0.5 * sd, s = o.sign();
    return std::exp(-o.rate * o.years) * s *
           (forward * norm_cdf(s * d1) - o.strike * norm_cdf(s * (d1 - sd)));
}

enum class Average { Arithmetic, Geometric };

// The arithmetic average has no exact price. The geometric one moves almost in
// step with it, which makes it a very good control.
inline McPrice mc_asian(const OptionSpec& o, int dates, std::uint64_t paths, std::uint64_t seed,
                        Average average = Average::Arithmetic, bool control = true) {
    const std::uint64_t pairs = std::max<std::uint64_t>(paths / 2, 2);
    const double dt = o.years / dates, sd = o.vol * std::sqrt(dt), n = dates;
    const double up = std::exp((o.rate - o.dividend - 0.5 * o.vol * o.vol) * dt);
    const double discount = std::exp(-o.rate * o.years);
    const double known = geometric_asian_price(o, dates) / discount;
    // The geometric average is the middle path's average times a random part that
    // the flipped path inverts, so one exp() serves both.
    const double middle = o.spot * std::exp((o.rate - o.dividend - 0.5 * o.vol * o.vol) * o.years *
                                            (n + 1) / (2 * n));
    Random random(seed);
    ControlledMean sum;
    for (std::uint64_t i = 0; i < pairs; ++i) {
        double a = o.spot, b = o.spot, sum_a = 0, sum_b = 0, w = 0, sum_w = 0;
        for (int k = 0; k < dates; ++k) {
            const double z = sd * random.normal(), move = std::exp(z);
            a *= up * move;
            b *= up / move;
            w += z;
            sum_a += a;
            sum_b += b;
            sum_w += w;
        }
        const double g = std::exp(sum_w / n);
        const double geometric = 0.5 * (o.payoff(middle * g) + o.payoff(middle / g));
        if (average == Average::Geometric) sum.add(geometric);
        else
            sum.add(0.5 * (o.payoff(sum_a / n) + o.payoff(sum_b / n)),
                    control ? geometric - known : 0);
    }
    return {discount * sum.mean(), discount * sum.std_error(), 2 * pairs};
}

// ---- Greeks from the same paths, by automatic differentiation

// One antithetic pair, as a template so that it runs on plain numbers and on the
// tape. dates = 1 is a plain European option.
template <class T>
struct AsianPath {
    T spot, drift, sd, discount;  // drift and sd are for one step
    double sign, strike;
    int dates;

    AsianPath(const OptionSpec& o, int n, T s, T rate, T dividend, T vol, T years)
        : spot(s),
          drift((rate - dividend - 0.5 * vol * vol) * years / static_cast<double>(n)),
          sd(vol * root(years / static_cast<double>(n))),
          discount(grow(-rate * years)),
          sign(o.sign()),
          strike(o.strike),
          dates(n) {}

    T payoff(const double* z, double flip) const {
        T s = spot, sum = 0;
        for (int k = 0; k < dates; ++k) {
            s = s * grow(drift + sd * (flip * z[k]));
            sum = sum + s;
        }
        return discount * positive_part(sign * (sum / static_cast<double>(dates) - strike));
    }

private:
    static T grow(const T& x) {
        using std::exp;
        return exp(x);
    }
    static T root(const T& x) {
        using std::sqrt;
        return sqrt(x);
    }
};

// Greeks and their standard errors. Rho is the slope for the interest rate.
struct McGreeks {
    double price = 0, rho = 0;
    Greeks value, std_error;
};

// The average of the slopes is the slope of the average, as long as the payoff has
// no jump. A call or put has a corner but no jump, so delta, vega, theta and rho
// come from one walk back per path. The SLOPE of the payoff does jump at the
// strike, so gamma cannot come this way (it would be zero on every path). For
// European options gamma uses the other classic trick: weight each path's delta by
// how fast its chance changes with the price today. Asian gamma is left out (NaN).
inline McGreeks mc_greeks(const OptionSpec& o, int dates, std::uint64_t paths, std::uint64_t seed) {
    constexpr int kBatches = 32;  // the spread between batches gives the error
    const std::uint64_t pairs = std::max<std::uint64_t>(paths / 2 / kBatches, 2);
    const double sd = o.vol * std::sqrt(o.years);
    const double weight =
        o.sign() * std::exp(-o.rate * o.years) * o.strike / (o.spot * o.spot * sd);
    Random random(seed);
    std::vector<double> z(static_cast<std::size_t>(dates));
    ControlledMean price, delta, gamma, vega, theta, rho;
    for (int batch = 0; batch < kBatches; ++batch) {
        Tape tape;
        const Var spot = tape.input(o.spot), rate = tape.input(o.rate);
        const Var dividend = tape.input(o.dividend), vol = tape.input(o.vol);
        const Var years = tape.input(o.years);
        const std::size_t inputs = tape.mark();
        const AsianPath<Var> path(o, dates, spot, rate, dividend, vol, years);
        const std::size_t shared = tape.mark();
        double sum = 0, bend = 0;
        for (std::uint64_t i = 0; i < pairs; ++i) {
            for (double& x : z) x = random.normal();
            for (const double flip : {1.0, -1.0}) {
                const Var y = path.payoff(z.data(), flip);
                sum += y.value;
                tape.sweep(y, shared);
                if (dates == 1 && y.value > 0) bend += weight * flip * z[0];
            }
        }
        tape.sweep(inputs);
        const double each = 0.5 / static_cast<double>(pairs);
        price.add(sum * each);
        delta.add(tape.slope(spot) * each);
        vega.add(tape.slope(vol) * each);
        theta.add(-tape.slope(years) * each);  // less time left as time passes
        rho.add(tape.slope(rate) * each);
        gamma.add(dates == 1 ? bend * each : std::nan(""));
    }
    return {price.mean(),
            rho.mean(),
            {delta.mean(), gamma.mean(), vega.mean(), theta.mean()},
            {delta.std_error(), gamma.std_error(), vega.std_error(), theta.std_error()}};
}

// Every first-order Greek of the formula in one walk back. Gamma is the slope of
// delta, so it needs a second small tape.
inline Greeks ad_greeks(const OptionSpec& o) {
    Greeks g;
    Tape tape;
    const Var spot = tape.input(o.spot), rate = tape.input(o.rate);
    const Var dividend = tape.input(o.dividend), vol = tape.input(o.vol),
              years = tape.input(o.years);
    const std::size_t inputs = tape.mark();
    tape.sweep(black_scholes(o.sign(), spot, o.strike, rate, dividend, vol, years), inputs);
    g.delta = tape.slope(spot);
    g.vega = tape.slope(vol);
    g.theta = -tape.slope(years);

    Tape second;
    const Var s = second.input(o.spot);
    const double sd = o.vol * std::sqrt(o.years);
    const Var d1 = (log(s / o.strike) + (o.rate - o.dividend) * o.years) / sd + 0.5 * sd;
    const std::size_t start = s.at + 1;
    second.sweep(o.sign() * std::exp(-o.dividend * o.years) * norm_cdf(o.sign() * d1), start);
    g.gamma = second.slope(s);
    return g;
}

}  // namespace qb
