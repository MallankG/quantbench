#pragma once
// The hedging lab. Sell one option, hold just enough stock that a small price move costs
// nothing, and adjust that amount N times until the option ends. The profit would be
// exactly zero if we adjusted all the time. With N adjustments it misses, and the size of
// the miss (its standard deviation) is the hedging error.
//
// Derman and Kamal's rule: error = sqrt(pi / 4) * vega * volatility / sqrt(N). Four times
// as many adjustments halve the error. Trading costs pull the other way.
//
// Prices come from random numbers, or from the mid prices of a real day. On a real day
// the lab sells many short options, one after another, each at the money. Nobody knows
// the volatility ahead, so it is taken from the time just before the option starts.
#include <map>
#include <random>

#include "qb/backtest/run.hpp"
#include "qb/backtest/stats.hpp"
#include "qb/pricer/black_scholes.hpp"

namespace qb::backtest {

struct HedgeRequest {
    bool tape = false;  // false: simulated prices
    std::vector<int> rebalances = {5, 10, 21, 42, 84, 168};
    double cost_per_share = 0;
    // Simulated only. The defaults are those of QuantLib's DiscreteHedging example.
    int paths = 20'000;
    double spot = 100, strike = 100, vol = 0.2, rate = 0.05, years = 1.0 / 12;
    std::uint64_t seed = 1;
    // Tape only.
    double minutes = 60;     // life of one option
    bool hindsight = false;  // use the volatility that really came. Peeking: only to explain

    static HedgeRequest from_json(const json& j);  // throws BadRequest
};

struct HedgePoint {
    int rebalances = 0;
    // All in percent of the option's price at the start.
    double error = 0, error_se = 0;  // standard deviation of the profit before costs
    double cost = 0;                 // average
    double mean = 0;                 // average profit before costs
    double total = 0;                // typical size of the profit after costs (root mean square)
    double rule = 0;                 // Derman and Kamal
};
struct HedgeResult {
    std::vector<HedgePoint> points;
    double option_price = 0;  // dollars; simulated only
    std::size_t options = 0;  // how many were hedged
    json to_json() const;
};

struct HedgeOutcome {
    double profit = 0, cost = 0;
};

// Hedges one sold option along `prices`: prices[i] is the stock at step i of N, N + 1 in all.
inline HedgeOutcome hedge_once(OptionSpec o, const std::vector<double>& prices,
                               double cost_per_share) {
    const std::size_t n = prices.size() - 1;
    const double years = o.years, step = years / static_cast<double>(n);
    const double growth = std::exp(o.rate * step);
    o.spot = prices[0];
    double cash = bs_price(o), stock = 0;
    HedgeOutcome out;
    const auto hold = [&](double shares, double price) {
        cash -= (shares - stock) * price;
        out.cost += std::abs(shares - stock) * cost_per_share;
        stock = shares;
    };
    for (std::size_t i = 0; i < n; ++i) {
        o.spot = prices[i];
        o.years = years - static_cast<double>(i) * step;
        hold(bs_delta(o), prices[i]);
        cash *= growth;
    }
    hold(0, prices[n]);
    out.profit = cash - o.payoff(prices[n]);
    return out;
}

inline double derman_kamal(const OptionSpec& o, int rebalances) {
    return std::sqrt(std::numbers::pi / 4) * bs_greeks(o).vega * o.vol / std::sqrt(rebalances);
}

inline HedgeResult hedge_simulated(const HedgeRequest& r) {
    OptionSpec o;
    o.type = OptionType::Call;
    o.spot = r.spot, o.strike = r.strike, o.rate = r.rate, o.vol = r.vol, o.years = r.years;
    HedgeResult result;
    result.option_price = bs_price(o);
    // Percentages of next to nothing are huge, random numbers.
    if (result.option_price < 1e-4 * r.spot)
        throw BadRequest("too_cheap",
                         "this option is worth less than 0.01% of the stock, so percentages of its "
                         "price say nothing. Take a strike closer to spot, more years or more vol");
    result.options = static_cast<std::size_t>(r.paths);
    const double percent = 100 / result.option_price;
    for (const int n : r.rebalances) {
        std::mt19937_64 rng(r.seed);
        std::normal_distribution<double> normal;
        const double step = o.years / n, drift = (o.rate - o.vol * o.vol / 2) * step;
        const double sd = o.vol * std::sqrt(step);
        std::vector<double> prices(static_cast<std::size_t>(n) + 1, o.spot);
        Moments profit, square, cost;
        for (int p = 0; p < r.paths; ++p) {
            for (std::size_t i = 1; i < prices.size(); ++i)
                prices[i] = prices[i - 1] * std::exp(drift + sd * normal(rng));
            const HedgeOutcome h = hedge_once(o, prices, r.cost_per_share);
            profit.add(h.profit * percent);
            cost.add(h.cost * percent);
            const double after = (h.profit - h.cost) * percent;
            square.add(after * after);
        }
        // The profits have fatter tails than a bell curve, so the error of the standard
        // deviation is somewhat larger than this usual formula says.
        result.points.push_back({n, profit.sd(), profit.sd() / std::sqrt(2.0 * (r.paths - 1)),
                                 cost.mean, profit.mean, std::sqrt(square.mean),
                                 derman_kamal(o, n) * percent});
    }
    return result;
}

// ------------------------------------------------------------- real prices

struct PricePoint {
    std::uint64_t ts;
    double price;  // dollars
};
using PriceDay = std::vector<PricePoint>;  // one stock on one day, in time order

// Notes the mid price each time it changes, while the stock trades normally.
class MidRecorder {
public:
    explicit MidRecorder(std::uint32_t max_orders = 1U << 19) : book_(max_orders) {}
    void on_event(const Event& e) {
        book_.apply(
            e,
            [&](const Quote& q) {
                if (!book_.trading() || q.bid == 0 || q.ask == 0 || q.bid >= q.ask) return;
                const double mid = (static_cast<double>(q.bid) + q.ask) / 20'000;
                if (day_.empty() || day_.back().price != mid) day_.push_back({q.ts, mid});
            },
            [](const Trade&) {});
    }
    const PriceDay& day() const noexcept { return day_; }
    bool clean() const noexcept { return book_.clean(); }

private:
    BookBuilder book_;
    PriceDay day_;
};
template <class Scan>
PriceDay mid_prices(Scan&& scan) {
    MidRecorder m;
    scan([&](const Event& e) { m.on_event(e); });
    return m.day();
}
// The last price at or before `ts`; 0 when there was none.
inline double price_at(const PriceDay& day, std::uint64_t ts) {
    const auto it = std::upper_bound(day.begin(), day.end(), ts,
                                     [](std::uint64_t t, const PricePoint& p) { return t < p.ts; });
    return it == day.begin() ? 0 : std::prev(it)->price;
}
inline std::vector<double> prices_between(const PriceDay& day, std::uint64_t from, std::uint64_t to,
                                          std::size_t steps) {
    std::vector<double> out;
    for (std::size_t i = 0; i <= steps; ++i)
        out.push_back(price_at(day, from + (to - from) * i / steps));
    return out;
}
// Volatility per square root of a year, from equal steps.
inline double realized_vol(const std::vector<double>& prices, double years) {
    double sum = 0;
    for (std::size_t i = 1; i < prices.size(); ++i) {
        const double move = std::log(prices[i] / prices[i - 1]);
        sum += move * move;
    }
    return std::sqrt(sum / years);
}

// `groups`: which prices share their luck. Days of several stocks with the same number
// are one group; the error bars come from leaving out one group at a time (jackknife).
inline HedgeResult hedge_tape(const HedgeRequest& r, const std::vector<PriceDay>& days,
                              const std::vector<std::size_t>& groups) {
    constexpr std::uint64_t kOpen = (9 * 60 + 31) * 60 * kNanos,
                            kClose = (15 * 60 + 55) * 60 * kNanos;
    // Finer than any sensible number of rebalances. If the two were equal, the "right"
    // volatility would be fitted to exactly the prices we trade at, and look too good.
    constexpr std::size_t kVolSteps = 180;
    constexpr double kYear = 252 * 390;  // trading minutes in a year
    const auto life = static_cast<std::uint64_t>(r.minutes * 60e9);
    HedgeResult result;
    struct Sum {
        double n = 0, x = 0, xx = 0;
        double sd() const { return std::sqrt(std::max(0.0, (xx - x * x / n) / (n - 1))); }
    };
    for (const int n : r.rebalances) {
        Moments cost, square;
        std::map<std::size_t, Sum> by_group;
        Sum all;
        for (std::size_t d = 0; d < days.size(); ++d) {
            const PriceDay& day = days[d];
            for (std::uint64_t from = kOpen + life; from + life <= kClose; from += life) {
                if (day.empty() || day.back().ts < from + life) break;  // the data ends here
                OptionSpec o;
                o.type = OptionType::Call;
                o.years = r.minutes / kYear;
                const auto before = prices_between(day, from - life, from, kVolSteps);
                if (before.front() == 0) continue;  // no price yet
                o.vol = realized_vol(
                    r.hindsight ? prices_between(day, from, from + life, kVolSteps) : before,
                    o.years);
                const auto prices =
                    prices_between(day, from, from + life, static_cast<std::size_t>(n));
                o.spot = o.strike = prices[0];
                const double sold_at = bs_price(o);
                if (!(sold_at > 0)) continue;  // the price stood still: such an option is free
                const HedgeOutcome h = hedge_once(o, prices, r.cost_per_share);
                const double profit = 100 * h.profit / sold_at, paid = 100 * h.cost / sold_at;
                cost.add(paid);
                square.add((profit - paid) * (profit - paid));
                // One option per group when no groups were given.
                const std::size_t group = groups.empty() ? cost.n : groups[d];
                for (Sum* s : {&all, &by_group[group]})
                    s->n += 1, s->x += profit, s->xx += profit * profit;
            }
        }
        result.options = cost.n;
        if (cost.n < 3)
            throw BadRequest("too_short",
                             "the day is too short for options of this length: "
                             "at least 3 are needed after a first stretch for volatility");
        const auto g = static_cast<double>(by_group.size());
        double spread = 0;
        for (const auto& [id, s] : by_group) {
            const Sum rest{all.n - s.n, all.x - s.x, all.xx - s.xx};
            if (rest.n > 1) spread += (rest.sd() - all.sd()) * (rest.sd() - all.sd());
        }
        // At the money, vega * volatility is very nearly the option's price, so in
        // percent the rule is the same for every stock.
        const double rule = 100 * std::sqrt(std::numbers::pi / 4) / std::sqrt(n);
        // One group alone cannot say how much days differ.
        const double se = g > 1 ? std::sqrt(spread * (g - 1) / g) : std::nan("");
        result.points.push_back({n, all.sd(), se, cost.mean,
                                 all.x / all.n, std::sqrt(square.mean), rule});
    }
    return result;
}

// ------------------------------------------------------------------ facade

inline HedgeRequest HedgeRequest::from_json(const json& j) {
    if (!j.is_object()) throw BadRequest("bad_request", "the body must be a JSON object");
    HedgeRequest r;
    const auto whole = [](const json& v, const char* name, double min, double max) {
        const double n = detail::number(v, name, min, max);
        if (n != std::floor(n))
            throw BadRequest("bad_value", std::string(name) + " must be a whole number");
        return static_cast<int>(n);
    };
    for (const auto& [key, v] : j.items()) {
        if (key == "source") {
            const std::string s = detail::text(v, "source");
            if (s != "simulated" && s != "tape")
                throw BadRequest("bad_value", "source must be simulated or tape");
            r.tape = s == "tape";
        } else if (key == "rebalances") {
            if (!v.is_array() || v.empty() || v.size() > 12)
                throw BadRequest("bad_value", "rebalances must be a list of 1 to 12 numbers");
            r.rebalances.clear();
            for (const json& n : v) r.rebalances.push_back(whole(n, "rebalances", 1, 1'000));
        } else if (key == "hindsight") {
            if (!v.is_boolean()) throw BadRequest("bad_value", "hindsight must be true or false");
            r.hindsight = v.get<bool>();
        } else if (key == "paths") r.paths = whole(v, "paths", 100, 100'000);
        else if (key == "seed") r.seed = static_cast<std::uint64_t>(whole(v, "seed", 0, 1e9));
        else if (key == "cost_per_share")
            r.cost_per_share = detail::number(v, "cost_per_share", 0, 1);
        else if (key == "spot") r.spot = detail::number(v, "spot", 1, 10'000);
        else if (key == "strike") r.strike = detail::number(v, "strike", 1, 10'000);
        else if (key == "vol") r.vol = detail::number(v, "vol", 0.01, 3);
        else if (key == "rate") r.rate = detail::number(v, "rate", 0, 0.5);
        else if (key == "years") r.years = detail::number(v, "years", 0.001, 5);
        else if (key == "minutes") r.minutes = detail::number(v, "minutes", 1, 120);
        else if (key != "day" && key != "symbol")  // those two are for the caller's own lookup
            throw BadRequest("unknown_field", "no field '" + key.substr(0, 40) + "'");
    }
    double steps = 0;
    for (const int n : r.rebalances) steps += static_cast<double>(n) * r.paths;
    if (!r.tape && steps > 2e7)
        throw BadRequest("too_much_work",
                         "paths times the sum of all rebalances must stay below "
                         "20 million");
    if (r.strike > 1.5 * r.spot || r.strike < r.spot / 1.5)
        throw BadRequest("bad_value", "strike must be within a factor of 1.5 of spot");
    return r;
}

// `days` is needed only for the tape: see mid_prices().
inline HedgeResult run_hedge(const HedgeRequest& r, const std::vector<PriceDay>& days = {},
                             const std::vector<std::size_t>& groups = {}) {
    return r.tape ? hedge_tape(r, days, groups) : hedge_simulated(r);
}

inline json HedgeResult::to_json() const {
    const auto round = [](double x) { return std::round(x * 1e4) / 1e4; };
    json list = json::array();
    for (const HedgePoint& p : points)
        list.push_back({{"rebalances", p.rebalances},
                        {"error", round(p.error)},
                        {"error_se", std::isnan(p.error_se) ? json() : json(round(p.error_se))},
                        {"cost", round(p.cost)},
                        {"mean", round(p.mean)},
                        {"total", round(p.total)},
                        {"rule", round(p.rule)}});
    json out{{"points", list},
             {"unit", "percent of the option's price"},
             {"options", options},
             {"caveat",
              "The option is made up and the price is the middle between buyers and sellers, "
              "which nobody can trade at for free. Costs are a setting, not a measurement."}};
    if (option_price > 0) out["option_price"] = round(option_price);
    return out;
}

}  // namespace qb::backtest
