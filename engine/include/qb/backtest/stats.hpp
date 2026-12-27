#pragma once
// Averages with honest error bars.
#include <cmath>
#include <cstddef>
#include <vector>

namespace qb::backtest {

// How wide a 95% interval is, in standard errors, when the standard error itself was
// guessed from n values (Student's t with n - 1 degrees of freedom). With 5 days it is
// 2.78 and not 1.96, because 5 days say little about how much days differ.
inline double t95(std::size_t n) {
    static constexpr double table[] = {12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306,
                                       2.262,  2.228, 2.201, 2.179, 2.160, 2.145, 2.131, 2.120,
                                       2.110,  2.101, 2.093, 2.086, 2.080, 2.074, 2.069, 2.064,
                                       2.060,  2.056, 2.052, 2.048, 2.045, 2.042};
    if (n < 2) return INFINITY;
    const std::size_t freedom = n - 1;
    if (freedom <= 30) return table[freedom - 1];
    return 1.96 + 2.5 / static_cast<double>(freedom);  // within 0.002 from here on
}

struct Moments {  // Welford's method: mean and spread in one pass
    std::size_t n = 0;
    double mean = 0, m2 = 0;
    void add(double x) noexcept {
        ++n;
        const double d = x - mean;
        mean += d / static_cast<double>(n);
        m2 += d * (x - mean);
    }
    // Rounding can push m2 a hair below zero when all values are the same.
    double variance() const noexcept {
        return n > 1 ? std::fmax(m2, 0.0) / static_cast<double>(n - 1) : 0;
    }
    double sd() const noexcept { return std::sqrt(variance()); }
    double half95() const {
        return n > 1 ? t95(n) * sd() / std::sqrt(static_cast<double>(n)) : INFINITY;
    }
    // The error of sd() itself, when the values are close to a bell curve.
    double sd_half95() const {
        return n > 1 ? 1.96 * sd() / std::sqrt(2 * static_cast<double>(n - 1)) : INFINITY;
    }
};

// Things that happen on one day share that day's luck, so 1,000 orders of one day are
// not 1,000 independent answers. Give every day ONE vote: its own average. The error
// bar then comes from how much the days differ ("clustered by day").
inline Moments by_day(const std::vector<double>& day_averages) {
    Moments m;
    for (const double x : day_averages) m.add(x);
    return m;
}

}  // namespace qb::backtest
