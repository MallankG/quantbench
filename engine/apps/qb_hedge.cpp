// The hedging lab: Derman and Kamal's rule on simulated prices, then the same hedge on
// real prices, and what happens to the rule there.
//   qb_hedge --out=results [day1.itch day2.itch ...]
#include "qb/backtest/day_file.hpp"
#include "qb/backtest/hedge.hpp"
#include "qb/backtest/options.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

constexpr const char* kUrl =
    "https://rkapl123.github.io/QLAnnotatedSource/d8/d8b/_discrete_hedging_8cpp-example.html";
constexpr const char* kSource = "Derman and Kamal's rule, as in QuantLib's DiscreteHedging example";

json points_of(const HedgeResult& h) { return h.to_json()["points"]; }

void simulated(std::vector<ResultRow>& rows, json& curves) {
    HedgeRequest r;
    r.paths = 50'000;
    r.rebalances = {21, 84};
    const HedgeResult h = run_hedge(r);
    ResultRow row;
    row.suite = "hedging";
    row.unit = "dollars";
    row.better = "match";
    row.data = "simulated prices";
    row.settings =
        "one sold call, one month, stock and strike 100, volatility 20%, interest 5%, no costs, "
        "50,000 paths. Counts as a match within 5%, because the rule itself is an approximation";
    const auto judge = [&](double ours, double theirs) {
        const double off = std::abs(ours / theirs - 1);
        row.status = off <= 0.05 ? "done" : "missed";
        row.why = off <= 0.05 ? "" : "off by " + json(std::round(off * 1e3) / 10).dump() + "%";
    };
    const double dollars = h.option_price / 100;
    for (const HedgePoint& p : h.points) {
        const double theirs = p.rule * dollars, ours = p.error * dollars;
        row.id = "hedge-error-" + std::to_string(p.rebalances);
        row.name = "Hedging error with " + std::to_string(p.rebalances) + " trades";
        row.metric = "standard deviation of the profit";
        row.published = published(std::round(theirs * 1e4) / 1e4, kSource, kUrl);
        row.reproduced = number(ours, 1.96 * p.error_se * dollars,
                                "the published number is the rule's value for this option");
        judge(ours, theirs);
        rows.push_back(row);
    }
    const HedgePoint &few = h.points[0], &many = h.points[1];
    const double ratio = few.error / many.error;
    row.id = "hedge-four-times-the-trades";
    row.name = "Four times the trades: how many times smaller is the error?";
    row.metric = "error with 21 trades / error with 84 trades";
    row.unit = "times";
    row.published = published(2, kSource, kUrl);
    row.reproduced = number(
        ratio, 1.96 * ratio * std::hypot(few.error_se / few.error, many.error_se / many.error), "");
    judge(ratio, 2);
    rows.push_back(row);

    r.rebalances = {1, 2, 5, 10, 21, 42, 84, 168, 336};
    r.paths = 20'000;
    curves["simulated"] = points_of(run_hedge(r));
    r.cost_per_share = 0.01;
    curves["simulated_with_costs"] = points_of(run_hedge(r));
}

// All stocks in one pass, keeping only the mid prices.
std::vector<PriceDay> load_mids(const std::string& path, const std::vector<std::string>& symbols) {
    const MappedFile file(path);
    file.will_read_in_order();
    std::vector<std::unique_ptr<MidRecorder>> recorders(65536);
    std::map<std::string, le::SymbolId> locate;
    ItchDecoder decoder(
        [&](le::SymbolId s, const Event& e) {
            if (recorders[s]) recorders[s]->on_event(e);
        },
        [&](le::SymbolId s, const std::string& name) {
            if (std::find(symbols.begin(), symbols.end(), name) == symbols.end()) return;
            recorders[s] = std::make_unique<MidRecorder>();
            locate[name] = s;
        });
    if (decoder.buffer(file.data(), file.size()) != file.size() || decoder.counts().bad != 0)
        throw std::runtime_error(path + ": broken or cut off");
    std::vector<PriceDay> out;
    for (const std::string& name : symbols) {
        if (!locate.contains(name)) throw std::runtime_error(path + ": no stock " + name);
        const MidRecorder& m = *recorders[locate[name]];
        if (!m.clean())
            throw std::runtime_error(path + ": the book of " + name + " does not add up");
        out.push_back(m.day());
    }
    return out;
}

void tape(std::vector<ResultRow>& rows, json& curves, const std::vector<std::string>& files,
          const std::vector<std::string>& symbols) {
    std::vector<PriceDay> prices;
    std::vector<std::size_t> day_number;
    std::vector<std::string> days;
    for (const std::string& path : files) {
        for (PriceDay& d : load_mids(path, symbols)) {
            prices.push_back(std::move(d));
            day_number.push_back(days.size());
        }
        days.push_back(day_of(path));
        std::printf("%s read\n", days.back().c_str());
        std::fflush(stdout);
    }
    HedgeRequest r;
    r.tape = true;
    r.rebalances = {1, 2, 4, 8, 15, 30, 60};
    r.cost_per_share = 0.009;
    const HedgeResult real = run_hedge(r, prices, day_number);
    r.hindsight = true;
    const HedgeResult hindsight = run_hedge(r, prices, day_number);
    curves["tape"] = points_of(real);
    curves["tape_right_volatility"] = points_of(hindsight);
    curves["tape_days"] = days;
    curves["tape_options"] = real.options;

    ResultRow row;
    row.suite = "hedging";
    row.better = "none";
    row.data = "Nasdaq ITCH, " + join(days);
    row.settings =
        "sold calls at the money that live 60 minutes, one after another from 10:31, on " +
        join(symbols) + ", " + std::to_string(real.options) +
        " options in all. Volatility from the 60 minutes before. "
        "Costs of $0.009 a share: half a one-cent spread and a fee of $0.004. Error bars: "
        "leaving out one day at a time";
    const auto t = t95(days.size());
    const auto add = [&](const std::string& id, const std::string& name, const std::string& metric,
                         const std::string& unit, double value, double error,
                         const std::string& note) {
        row.id = "hedge-real-" + id;
        row.name = name;
        row.metric = metric;
        row.unit = unit;
        row.own = number(value, error, note);
        rows.push_back(row);
    };
    const std::string percent = "percent of the option's price";
    const auto find = [](const HedgeResult& h, int n) {
        return *std::find_if(h.points.begin(), h.points.end(),
                             [n](const HedgePoint& p) { return p.rebalances == n; });
    };
    for (const int n : {15, 60}) {
        const HedgePoint p = find(real, n), q = find(hindsight, n);
        const auto rounded = [](double x) { return json(std::round(x * 10) / 10).dump(); };
        add("error-" + std::to_string(n),
            "Real prices, hedging error with " + std::to_string(n) + " trades",
            "standard deviation of the profit", percent, p.error, t * p.error_se,
            "the rule says " + rounded(p.rule) + ". With the volatility that really came it is " +
                rounded(q.error));
        add("cost-" + std::to_string(n),
            "Real prices, trading costs with " + std::to_string(n) + " trades", "average cost",
            percent, p.cost, INFINITY, "a setting, not a measurement");
    }
    const HedgePoint few = find(real, 15), many = find(real, 60);
    const double ratio = few.error / many.error;
    add("four-times-the-trades",
        "Real prices: four times the trades, how many times smaller is the error?",
        "error with 15 trades / error with 60 trades", "times", ratio, INFINITY, "the rule says 2");
}
}  // namespace

int main(int argc, char** argv) {
    return run_tool([&] {
        const Options args(argc, argv,
                           {{"out", "results"},
                            {"symbols",
                             "BAC,CSCO,F,INTC,PFE,AAPL,MSFT,NVDA,AMZN,TSLA,AMD,GOOGL,META,"
                             "JPM,XOM,KO,T,WMT,MU,VZ"}});
        std::vector<ResultRow> rows;
        json curves{{"unit", "percent of the option's price"}};
        simulated(rows, curves);
        if (!args.files.empty()) tape(rows, curves, args.files, split(args["symbols"]));
        write_file(args["out"] + "/hedging.json", to_json(rows));
        write_file(args["out"] + "/curves/hedging.json", curves);
    });
}
