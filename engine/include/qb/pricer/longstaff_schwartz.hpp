#pragma once
// Longstaff and Schwartz (2001): price an American option by simulation.
//
// The hard question on each path is "use it now, or wait?". What waiting is worth
// depends on the future, which a real holder does not know. The answer: look at
// all paths together. Fit a curve of "what waiting paid in the end" against
// today's stock price, and let each path use the curve, not its own future.
//
// As in the paper: 50 dates a year, half the paths are mirror images, the curve is
// a constant plus three weighted Laguerre polynomials of stock / strike, only paths
// where using the option would pay something enter the fit, and the fit uses the
// cash that was really received later, not an older fitted value.
#include <array>
#include <cstdint>
#include <vector>

#include "qb/pricer/black_scholes.hpp"
#include "qb/pricer/monte_carlo.hpp"
#include "qb/pricer/random.hpp"

namespace qb {

// Fits y = sum of weight[j] * x[j] over any number of rows, in fixed memory.
// Rows go into a small table. When it is full, Householder reflections squeeze it
// into a triangle that holds the same information, and new rows go below it.
// The textbook way (normal equations) squares the inputs' closeness to each other.
// These four curves look so alike near the first dates that it would leave few
// correct digits.
template <std::size_t N>
class LeastSquares {
public:
    void add(const std::array<double, N>& x, double y) noexcept {
        for (std::size_t c = 0; c < N; ++c) table_[c][rows_] = x[c];
        table_[N][rows_] = y;
        if (++rows_ == kRows) squeeze();
    }
    std::array<double, N> solve() noexcept {
        squeeze();
        std::array<double, N> w{};
        for (std::size_t c = N; c-- > 0;) {
            double left = table_[N][c], length = 0;
            for (std::size_t r = 0; r <= c; ++r) length += table_[c][r] * table_[c][r];
            // A curve that adds nothing new to the ones before it is left out.
            if (std::abs(table_[c][c]) <= 1e-10 * std::sqrt(length)) continue;
            for (std::size_t j = c + 1; j < N; ++j) left -= table_[j][c] * w[j];
            w[c] = left / table_[c][c];
        }
        return w;
    }

private:
    static constexpr std::size_t kRows = 128;

    void squeeze() noexcept {
        for (std::size_t c = 0; c < N && c < rows_; ++c) {
            double* const col = table_[c];
            double tail = 0;
            for (std::size_t r = c + 1; r < rows_; ++r) tail += col[r] * col[r];
            if (tail == 0) continue;
            // Reflect the column onto its first entry. The sign avoids cancellation.
            const double length = std::sqrt(col[c] * col[c] + tail);
            const double target = col[c] > 0 ? -length : length;
            const double head = col[c] - target;
            const double scale = 2 / (head * head + tail);
            for (std::size_t j = c + 1; j <= N; ++j) {
                double* const other = table_[j];
                double dot = head * other[c];
                for (std::size_t r = c + 1; r < rows_; ++r) dot += col[r] * other[r];
                dot *= scale;
                other[c] -= dot * head;
                for (std::size_t r = c + 1; r < rows_; ++r) other[r] -= dot * col[r];
            }
            col[c] = target;
            for (std::size_t r = c + 1; r < rows_; ++r) col[r] = 0;
        }
        // What is left of y below the triangle is the part no curve can explain.
        if (rows_ > N) rows_ = N;
    }

    double table_[N + 1][kRows] = {};
    std::size_t rows_ = 0;
};

// 1, then exp(-x/2) times: 1, 1 - x, 1 - 2x + x^2 / 2.
inline std::array<double, 4> laguerre_basis(double x) noexcept {
    const double w = std::exp(-0.5 * x);
    return {1, w, w * (1 - x), w * (1 - 2 * x + 0.5 * x * x)};
}

struct LsmPrice {
    double price = 0, std_error = 0;
    double delta = 0, vega = 0;
    std::uint64_t paths = 0;
    int dates = 0;
};

inline LsmPrice longstaff_schwartz(const OptionSpec& o, std::uint64_t paths, int dates,
                                   std::uint64_t seed) {
    if (o.type == OptionType::Call) {
        // Solved as a put with stock and cash swapped, as in grid.hpp. The curves are flat
        // where stock / strike is large, which is where calls pay. They would tell the
        // holder to use a good call far too early.
        const OptionSpec put{OptionType::Put, o.style, o.strike, o.spot,
                             o.dividend,      o.rate,  o.vol,    o.years};
        LsmPrice r = longstaff_schwartz(put, paths, dates, seed);
        r.delta = (r.price - o.strike * r.delta) / o.spot;
        return r;
    }
    const std::size_t pairs = std::max<std::size_t>(paths / 2, 50);
    const double dt = o.years / dates, step_discount = std::exp(-o.rate * dt);
    const double drift = o.rate - o.dividend - 0.5 * o.vol * o.vol;
    Random random(seed);

    // Only the present date is in memory. We draw each path from its END and fill
    // in earlier dates as we walk back (a Brownian bridge): given the value w at
    // time t2, the value at an earlier t1 is normal with average w * t1 / t2 and
    // variance t1 * (t2 - t1) / t2. The paths follow the same law as if they were
    // drawn forwards, at 1/50th of the memory for a one-year option.
    std::vector<double> w(pairs);
    std::vector<double> paid(2 * pairs);    // what the path pays when it is used
    std::vector<double> waited(2 * pairs);  // the same, worth on the present date
    std::vector<int> used(2 * pairs, dates);
    std::vector<double> stock(2 * pairs);
    const auto place = [&](int date) {
        const double middle = o.spot * std::exp(drift * dt * date);
        for (std::size_t i = 0; i < pairs; ++i) {
            const double move = std::exp(o.vol * w[i]);
            stock[2 * i] = middle * move;
            stock[2 * i + 1] = middle / move;
        }
    };
    for (double& x : w) x = std::sqrt(o.years) * random.normal();
    place(dates);
    for (std::size_t i = 0; i < 2 * pairs; ++i) paid[i] = waited[i] = o.payoff(stock[i]);

    for (int date = dates - 1; date > 0; --date) {
        const double keep = static_cast<double>(date) / (date + 1), spread = std::sqrt(keep * dt);
        for (double& x : w) x = keep * x + spread * random.normal();
        place(date);
        LeastSquares<4> fit;
        for (std::size_t i = 0; i < 2 * pairs; ++i) {
            waited[i] *= step_discount;
            if (o.payoff(stock[i]) > 0)
                fit.add(laguerre_basis(stock[i] / o.strike), waited[i] / o.strike);
        }
        const auto c = fit.solve();
        for (std::size_t i = 0; i < 2 * pairs; ++i) {
            const double now = o.payoff(stock[i]);
            if (now <= 0) continue;
            const auto b = laguerre_basis(stock[i] / o.strike);
            const double wait = c[0] + c[1] * b[1] + c[2] * b[2] + c[3] * b[3];
            if (now > wait * o.strike) {
                paid[i] = waited[i] = now;
                used[i] = date;
            }
        }
    }

    // A path and its mirror image are not independent, but two pairs are. So the
    // error comes from the averages of pairs. The slopes keep each path's date of
    // use fixed: at the best date, moving it a little changes nothing.
    ControlledMean price, delta, vega;
    for (std::size_t i = 0; i < pairs; ++i) {
        double p = 0, d = 0, v = 0;
        for (const std::size_t k : {2 * i, 2 * i + 1}) {
            if (paid[k] <= 0) continue;
            const double time = used[k] * dt, discount = std::exp(-o.rate * time);
            const double end = o.strike + o.sign() * paid[k];
            const double noise = (std::log(end / o.spot) - drift * time) / o.vol;
            p += 0.5 * discount * paid[k];
            d += 0.5 * discount * o.sign() * end / o.spot;
            v += 0.5 * discount * o.sign() * end * (noise - o.vol * time);
        }
        price.add(p);
        delta.add(d);
        vega.add(v);
    }
    LsmPrice r{price.mean(), price.std_error(), delta.mean(), vega.mean(), 2 * pairs, dates};
    if (o.payoff(o.spot) > 0 && o.payoff(o.spot) >= r.price) {  // using it today beats every plan
        r.price = o.payoff(o.spot);
        r.std_error = 0;
        r.delta = o.sign();
        r.vega = 0;
    }
    return r;
}

}  // namespace qb
