// One backtest from the command line. Prints the same JSON as POST /backtest.
//   qb_backtest --symbol=BAC --request='{"strategy":"maker","latency_us":100}' day.itch
//   qb_backtest --request='{...}' --made-up=1         a made-up day, seed 1
//   qb_backtest --request='{...}' --simulated=1       the simulated market that reacts
#include "le/demo/replay.hpp"
#include "qb/backtest/day_file.hpp"
#include "qb/backtest/options.hpp"
#include "qb/backtest/run.hpp"
#include "qb/backtest/simulated_market.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

void run(const Options& args) {
    json body = json::parse(args["request"], nullptr, false);
    BacktestRequest r = BacktestRequest::from_json(body);
    if (!args["symbol"].empty()) r.symbol = args["symbol"];
    if (args.count("simulated") != 0) {
        const BacktestResult result = with_strategy(r, [&](auto strategy) {
            SimulatedMarket m(r.session(), std::move(strategy), {.seed = args.count("simulated")});
            m.run();
            return collect(r, m.session());
        });
        json out = result.to_json();
        out["caveat"] =
            "The other traders are made up. This shows how the strategy behaves, "
            "not what it would earn.";
        std::printf("%s\n", out.dump(1).c_str());
        return;
    }
    std::vector<Event> events;
    if (args.count("made-up") != 0) {
        if (r.symbol.empty()) r.symbol = "BOLT";
        const auto day = le::demo::make_day(args.count("made-up"), 60);
        events = events_of(day.data(), day.size(), r.symbol);
    } else if (args.files.size() == 1 && !r.symbol.empty()) {
        r.day = day_of(args.files[0]);
        events = load_day(args.files[0], {r.symbol}).at(r.symbol);
    } else {
        throw std::invalid_argument("name one day file and --symbol, or use --made-up=1");
    }
    const auto scan = [&](auto&& f) {
        for (const Event& e : events) f(e);
    };
    std::printf("%s\n", run_backtest(scan, r).to_json().dump(1).c_str());
}
}  // namespace

int main(int argc, char** argv) {
    return run_tool([&] {
        run(Options(argc, argv,
                    {{"request", "{}"}, {"symbol", ""}, {"made-up", "0"}, {"simulated", "0"}}));
    });
}
