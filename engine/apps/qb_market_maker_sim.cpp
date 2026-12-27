// Market making twice: Avellaneda and Stoikov's own simulation next to the tables of
// their paper, then three strategies on real days with delay and costs.
//   qb_market_maker_sim --out=results [day1.itch day2.itch ...]
#include "qb/backtest/day_file.hpp"
#include "qb/backtest/options.hpp"
#include "qb/backtest/paper_simulation.hpp"
#include "qb/backtest/run.hpp"

namespace {

std::string plain_name(const std::string& strategy) {
    if (strategy == "maker") return "Simple maker";
    if (strategy == "maker_ofi") return "Maker with order flow";
    if (strategy == "avellaneda_stoikov") return "Avellaneda and Stoikov";
    return strategy;
}
using namespace qb;
using namespace qb::backtest;

constexpr const char* kUrl = "https://math.nyu.edu/%7Eavellane/HighFrequencyTrading.pdf";

struct PaperRow {  // Tables 1, 2 and 3
    int table;
    double gamma;
    bool follow;
    double spread, profit, profit_sd, inventory, inventory_sd;
};
constexpr PaperRow kPaper[] = {
    {1, 0.1, true, 1.49, 65.0, 6.6, 0.08, 2.9},  {1, 0.1, false, 1.49, 68.4, 12.7, 0.26, 8.4},
    {2, 0.01, true, 1.35, 68.6, 8.7, 0.12, 5.1}, {2, 0.01, false, 1.35, 68.8, 12.8, 0.09, 8.7},
    {3, 1.0, true, 3.02, 31.4, 5.0, 0.02, 1.7},  {3, 1.0, false, 3.02, 44.0, 11.0, 0.00, 5.1},
};

void paper(std::vector<ResultRow>& rows, std::size_t paths) {
    for (const PaperRow& p : kPaper) {
        const PaperOutcome small = simulate_paper(p.gamma, p.follow, 1'000, 1);
        const PaperOutcome big = simulate_paper(p.gamma, p.follow, paths, 2);
        const std::string who = p.follow ? "inventory" : "symmetric";
        const auto add = [&](const char* id, const char* metric, const char* unit, double theirs,
                             double ours, double error, double at_1000, double their_error) {
            ResultRow r;
            r.id = "maker-paper-t" + std::to_string(p.table) + "-" + who + "-" + id;
            r.suite = "market-maker";
            r.name = "Table " + std::to_string(p.table) + ", " + who + " strategy, gamma " +
                     json(p.gamma).dump() + ": " + metric;
            r.metric = metric;
            r.unit = unit;
            r.better = "match";
            r.published = published(
                theirs, "Avellaneda and Stoikov (2008), Table " + std::to_string(p.table), kUrl);
            r.reproduced =
                number(ours, error,
                       std::to_string(paths) + " paths. With 1000 paths, as in the paper: " +
                           json(std::round(at_1000 * 1e3) / 1e3).dump());
            const double off = std::abs(ours - theirs);
            if (off > their_error) {
                r.status = "missed";
                r.why = "off by " + json(std::round(off * 1e4) / 1e4).dump() + ", more than the " +
                        json(std::round(their_error * 1e4) / 1e4).dump() +
                        " that the paper's 1,000 random paths can explain";
            }
            r.data = "simulated prices";
            r.settings =
                "price 100, volatility 2, 200 steps of 0.005, k 1.5, A 140. Counts as a match "
                "within 3 standard errors of the paper's 1,000 paths plus its rounding";
            rows.push_back(r);
        };
        const double root = std::sqrt(1'000.0);
        // The spread has no random part: rounding, and 200 or 201 quotes in the average.
        add("spread", "average spread", "dollars", p.spread, big.spread.mean, 0, small.spread.mean,
            0.005 + 0.01 * p.gamma);
        add("profit", "average profit", "dollars", p.profit, big.profit.mean, big.profit.half95(),
            small.profit.mean, 3 * p.profit_sd / root + 0.05);
        add("profit-sd", "spread of profits (standard deviation)", "dollars", p.profit_sd,
            big.profit.sd(), big.profit.sd_half95(), small.profit.sd(),
            3 * p.profit_sd / root / std::sqrt(2.0) + 0.05);
        add("inventory", "average final inventory", "shares", p.inventory, big.inventory.mean,
            big.inventory.half95(), small.inventory.mean, 3 * p.inventory_sd / root + 0.005);
        add("inventory-sd", "spread of final inventories (standard deviation)", "shares",
            p.inventory_sd, big.inventory.sd(), big.inventory.sd_half95(), small.inventory.sd(),
            3 * p.inventory_sd / root / std::sqrt(2.0) + 0.05);
    }
}

constexpr double kLatencies[] = {0, 10, 100, 1'000, 10'000};  // microseconds
constexpr const char* kStrategies[] = {"maker", "maker_ofi", "avellaneda_stoikov"};
constexpr double kRebate = -0.002;  // the second set of costs: an exchange that pays us

struct Setup {
    std::string strategy;
    double latency;
    FillRule rule;
    bool operator<(const Setup& o) const {
        return std::tie(strategy, rule, latency) < std::tie(o.strategy, o.rule, o.latency);
    }
};
struct DaySum {  // over all stocks of one day
    double before = 0, after = 0, with_rebate = 0, shares = 0;
};

void real_days(std::vector<ResultRow>& rows, const std::vector<std::string>& files,
               const std::vector<std::string>& symbols, unsigned threads, const std::string& out) {
    std::vector<Setup> setups;
    for (const char* s : kStrategies) {
        for (const double l : kLatencies) setups.push_back({s, l, FillRule::Queue});
        setups.push_back({s, 100, FillRule::Strict});
    }
    std::map<Setup, std::vector<DaySum>> sums;
    std::vector<std::string> days;
    for (const std::string& path : files) {
        days.push_back(day_of(path));
        const DayEvents day = load_day(path, symbols);
        std::vector<BacktestRequest> requests;
        for (const std::string& symbol : symbols)
            for (const Setup& s : setups) {
                BacktestRequest r;
                r.day = days.back();
                r.symbol = symbol;
                r.strategy = s.strategy;
                r.latency_us = s.latency;
                r.fill_rule = s.rule;
                requests.push_back(r);
            }
        const auto results = sweep(
            requests,
            [&](const BacktestRequest& r) {
                return [&events = day.at(r.symbol)](auto&& f) {
                    for (const Event& e : events) f(e);
                };
            },
            threads);
        for (const Setup& s : setups) sums[s].emplace_back();
        const auto n = static_cast<double>(symbols.size());
        for (const BacktestResult& r : results) {
            DaySum& d =
                sums[{r.request.strategy, r.request.latency_us, r.request.fill_rule}].back();
            const auto passive = static_cast<double>(r.stats.passive_shares);
            const auto closing = static_cast<double>(r.stats.closing_shares);
            d.before += r.pnl_before / n;
            d.after += r.pnl_after / n;
            d.with_rebate += (r.pnl_before - passive * kRebate - closing * 0.003) / n;
            d.shares += (passive + closing) / n;
        }
        std::printf("%s done\n", days.back().c_str());
        std::fflush(stdout);
    }

    json curve = json::array();
    const BacktestRequest defaults;
    const std::string settings =
        "stocks " + join(symbols) +
        ", quotes of 100 shares, at most 1,000 held, 09:31 to 15:55, "
        "position closed at the end. maker: half spread $0.005, shift $0.001 per 100 shares. "
        "maker_ofi: the same, fair price moved by $0.002 per queue of order flow. "
        "avellaneda_stoikov: gamma 0.01 per 100 shares, volatility and k learned from the same "
        "day's past. Settings were chosen once and not tuned. Costs: $0.001 a share for quotes, "
        "$0.004 a share for closing. Error bars: each day is one vote";
    for (const auto& [setup, by] : sums) {
        const auto stat = [&days_ = by](double DaySum::*field) {
            std::vector<double> v;
            for (const DaySum& d : days_) v.push_back(d.*field);
            return by_day(v);
        };
        const Moments before = stat(&DaySum::before), after = stat(&DaySum::after),
                      rebate = stat(&DaySum::with_rebate), shares = stat(&DaySum::shares);
        const std::string rule = setup.rule == FillRule::Queue ? "queue" : "strict";
        const auto error = [](const Moments& m) {
            return std::isfinite(m.half95()) ? json(m.half95()) : json(nullptr);
        };
        curve.push_back({{"strategy", setup.strategy},
                         {"fill_rule", rule},
                         {"latency_us", setup.latency},
                         {"before", before.mean},
                         {"before_error", error(before)},
                         {"after", after.mean},
                         {"after_error", error(after)},
                         {"after_with_rebate", rebate.mean},
                         {"after_with_rebate_error", error(rebate)},
                         {"shares", shares.mean}});
        if (setup.latency != 100) continue;
        for (const bool costs : {false, true}) {
            const Moments& m = costs ? after : before;
            ResultRow r;
            r.id = "maker-real-" + setup.strategy + "-" + rule + (costs ? "-after" : "-before");
            r.suite = "market-maker";
            r.name = plain_name(setup.strategy) + " on real days, " + (costs ? "after" : "before") +
                     " costs" + (rule == "strict" ? ", filled only when the price goes past" : "");
            r.metric = "average profit per stock and day";
            r.unit = "dollars";
            r.better = "higher";
            r.own = number(m.mean, m.half95(),
                           m.mean + m.half95() < 0   ? "loses money"
                           : m.mean - m.half95() > 0 ? "above zero on these days; too few days to "
                                                       "conclude anything"
                                                     : "cannot be told apart from zero");
            r.data = "Nasdaq ITCH, " + join(days);
            r.settings = settings;
            rows.push_back(r);
        }
    }
    write_file(out + "/curves/market-maker-latency.json",
               {{"days", days},
                {"stocks", symbols},
                {"unit", "dollars per stock and day"},
                {"costs",
                 {{"fee_per_share", defaults.fee_per_share},
                  {"taker_fee_per_share", defaults.taker_fee_per_share},
                  {"rebate_case", {{"fee_per_share", kRebate}, {"taker_fee_per_share", 0.003}}}}},
                {"points", curve}});
}
}  // namespace

int main(int argc, char** argv) {
    return run_tool([&] {
        const Options args(argc, argv,
                           {{"out", "results"},
                            {"paths", "100000"},
                            {"threads", "2"},
                            {"symbols", "BAC,CSCO,F,INTC,PFE"}});
        std::vector<ResultRow> rows;
        paper(rows, args.count("paths"));
        if (!args.files.empty())
            real_days(rows, args.files, split(args["symbols"]),
                      static_cast<unsigned>(args.count("threads")), args["out"]);
        write_file(args["out"] + "/market-maker.json", to_json(rows));
    });
}
