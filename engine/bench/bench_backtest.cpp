// How fast is a backtest? Per event, and for many runs on several threads.
//   bench_backtest --out=results [day.itch]
// Without a file it uses a made-up day. Run it on a quiet machine.
#include <map>
#include <string>

#include "le/demo/replay.hpp"
#include "qb/backtest/day_file.hpp"
#include "qb/backtest/options.hpp"
#include "qb/backtest/queue_study.hpp"
#include "qb/backtest/run.hpp"
#include "qb/backtest/stats.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

// Seconds, once per repeat, after one run that nobody counts.
template <class F>
Moments timed(std::size_t repeats, F&& f) {
    Moments m;
    for (std::size_t i = 0; i <= repeats; ++i) {
        const auto start = std::chrono::steady_clock::now();
        f();
        const double s =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (i != 0) m.add(s);
    }
    return m;
}

void run(const Options& args) {
    std::vector<Event> events;
    std::string data = "made-up day, 60 minutes, seed 1";
    BacktestRequest request;
    QueueStudyConfig study_config;
    study_config.orders = 10'000;
    if (args.files.empty()) {
        const auto day = le::demo::make_day(1, 60);
        events = events_of(day.data(), day.size(), "BOLT");
        request.to = "10:29";
        request.half_spread = 0.01;
        study_config.from = request.session().from;
        study_config.to = request.session().to;
    } else {
        events = load_day(args.files[0], {args["symbol"]}).at(args["symbol"]);
        data = "Nasdaq ITCH, " + args["symbol"] + ", " + day_of(args.files[0]);
    }
    const std::size_t repeats = args.count("repeats");
    const auto n = static_cast<double>(events.size());
    const auto scan = [&](auto&& f) {
        for (const Event& e : events) f(e);
    };

    std::vector<ResultRow> rows;
    const auto add = [&](const std::string& id, const std::string& name, const std::string& metric,
                         const std::string& unit, const std::string& better, double value,
                         double error) {
        ResultRow r;
        r.id = "backtest-" + id;
        r.suite = "backtester";
        r.name = name;
        r.metric = metric;
        r.unit = unit;
        r.better = better;
        r.own = number(value, error, "average of " + std::to_string(repeats) + " runs");
        r.data = data + ", " + std::to_string(events.size()) + " events";
        r.settings = "quotes of 100 shares, 100 microseconds of simulated delay";
        rows.push_back(r);
        std::printf("%-42s %8.1f +- %.1f %s\n", name.c_str(), value, error, unit.c_str());
    };
    const auto per_event = [&](const std::string& id, const std::string& name, auto&& f) {
        const Moments s = timed(repeats, f);
        add(id, name, "time per event", "nanoseconds", "lower", s.mean / n * 1e9,
            s.half95() / n * 1e9);
    };
    per_event("book", "Only rebuild the book", [&] {
        QueueBook book;
        scan([&](const Event& e) { book.apply(e); });
    });
    const std::map<std::string, std::string> names{
        {"maker", "Backtest, simple maker"},
        {"maker_ofi", "Backtest, maker with order flow"},
        {"avellaneda_stoikov", "Backtest, Avellaneda and Stoikov"}};
    for (const char* s : {"maker", "maker_ofi", "avellaneda_stoikov"}) {
        request.strategy = s;
        per_event(s, names.at(s), [&] { run_backtest(scan, request); });
    }
    per_event("queue-study", "10,000 pairs of test orders in one pass", [&] {
        QueueStudy study(study_config);
        scan([&](const Event& e) { study.on_event(e); });
    });
    request.strategy = "maker";
    const std::vector<BacktestRequest> many(16, request);
    for (const unsigned threads : {1U, 2U, 4U}) {
        const Moments s = timed(
            repeats, [&] { sweep(many, [&](const BacktestRequest&) { return scan; }, threads); });
        const double rate = 16 * n / s.mean / 1e6;
        add("threads-" + std::to_string(threads),
            "16 backtests on " + std::to_string(threads) + " threads", "speed",
            "million events per second", "higher", rate, rate * s.half95() / s.mean);
    }
    if (!args["out"].empty()) write_file(args["out"] + "/backtester.json", to_json(rows));
}
}  // namespace

int main(int argc, char** argv) {
    return run_tool(
        [&] { run(Options(argc, argv, {{"out", ""}, {"repeats", "10"}, {"symbol", "BAC"}})); });
}
