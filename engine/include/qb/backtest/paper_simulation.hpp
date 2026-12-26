#pragma once
// The simulation of Avellaneda and Stoikov (2008), section 3.3: a dealer in a market
// where the price is a coin-flip walk and fills are random. Quoting `d` away from the
// mid price, the chance of a fill in one step is A * exp(-k * d) * dt. No queue, no costs.
#include <random>

#include "qb/backtest/stats.hpp"
#include "qb/backtest/strategies.hpp"

namespace qb::backtest {

struct PaperMarket {  // the settings printed in the paper
    double price = 100, end = 1, sigma = 2, step = 0.005, k = 1.5, arrivals = 140;
};
struct PaperOutcome {
    Moments spread, profit, inventory;  // one value per path
};

// `follow_inventory`: the paper's strategy, centred on the reservation price. Otherwise the
// "symmetric" one: the same average spread, always centred on the mid price.
inline PaperOutcome simulate_paper(double gamma, bool follow_inventory, std::size_t paths,
                                   std::uint64_t seed, const PaperMarket& m = {}) {
    const auto steps = static_cast<std::size_t>(std::lround(m.end / m.step));
    std::vector<double> width(steps), shift(steps);
    double average = 0;
    for (std::size_t i = 0; i < steps; ++i) {
        const double left = m.end - static_cast<double>(i) * m.step;
        width[i] = AvellanedaStoikov::width(gamma, m.sigma, left, m.k);
        shift[i] = AvellanedaStoikov::shift_per_unit(gamma, m.sigma, left);
        average += width[i] / static_cast<double>(steps);
    }
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u;
    const double jump = m.sigma * std::sqrt(m.step);
    PaperOutcome out;
    for (std::size_t path = 0; path < paths; ++path) {
        double price = m.price, cash = 0, spread = 0;
        int held = 0;
        for (std::size_t i = 0; i < steps; ++i) {
            const double half = (follow_inventory ? width[i] : average) / 2;
            const double lower = follow_inventory ? held * shift[i] : 0;
            const double bid = half + lower, ask = half - lower;  // distances from the mid price
            spread += (bid + ask) / static_cast<double>(steps);
            const bool bought = u(rng) < m.arrivals * std::exp(-m.k * bid) * m.step;
            const bool sold = u(rng) < m.arrivals * std::exp(-m.k * ask) * m.step;
            if (bought) ++held, cash -= price - bid;
            if (sold) --held, cash += price + ask;
            price += u(rng) < 0.5 ? jump : -jump;
        }
        out.spread.add(spread);
        out.profit.add(cash + held * price);
        out.inventory.add(held);
    }
    return out;
}

}  // namespace qb::backtest
