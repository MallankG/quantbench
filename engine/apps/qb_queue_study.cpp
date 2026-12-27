// The queue-position test of Moallemi and Yuan on real days, and their formula next to it.
//   qb_queue_study --out=results day1.itch day2.itch ...
#include "qb/backtest/day_file.hpp"
#include "qb/backtest/options.hpp"
#include "qb/backtest/queue_model.hpp"

namespace {
using namespace qb;
using namespace qb::backtest;

constexpr const char* kUrl =
    "https://drupalgsb-test.paas.cc.columbia.edu/sites/default/files-efs/pubfiles/25461/"
    "queue-value-2016.pdf";
constexpr const char* kSource = "Moallemi and Yuan (2016 draft)";

// Table 3 of the paper: measured by its backtest, and calculated by its formula.
struct Paper {
    const char* symbol;
    double fill, back, front;                    // backtest
    double model_fill, model_back, model_front;  // formula
    double spread;                               // Table 2, in cents
};
constexpr Paper kPaper[] = {
    {"BAC", 0.60, 0.14, 0.31, 0.62, 0.14, 0.36, 1.017},
    {"CSCO", 0.59, 0.07, 0.21, 0.63, 0.08, 0.24, 0.996},
    {"F", 0.64, 0.15, 0.23, 0.65, 0.13, 0.24, 1.005},
    {"INTC", 0.61, 0.09, 0.23, 0.64, 0.11, 0.28, 1.005},
    {"PFE", 0.58, 0.11, 0.21, 0.63, 0.12, 0.16, 1.007},
};
// Table 1: BAC in August 2013. Trades and jumps per minute, average trade size, average
// jump in ticks, impact in 1/10000 of the price per 1% of the day's volume, average queue.
struct PaperDay {
    double trades, size, jumps, jump, impact, queue;
};
constexpr PaperDay kPaperBac[] = {
    {1.43, 2270, 0.85, 0.86, 3.91, 46092}, {1.25, 2635, 0.57, 0.86, 3.97, 48454},
    {1.55, 2526, 0.79, 1.12, 4.41, 52845}, {2.25, 2435, 1.05, 0.91, 4.79, 48526},
    {1.27, 2481, 0.51, 0.82, 3.53, 52434}, {1.11, 2058, 0.56, 0.85, 3.68, 59337},
    {1.20, 2998, 0.53, 0.92, 3.84, 37617}, {1.74, 2091, 1.39, 1.14, 3.93, 42240},
    {1.38, 3669, 0.95, 1.03, 4.19, 46665}, {1.21, 1979, 0.72, 0.84, 4.87, 45502},
    {1.26, 2223, 0.67, 0.94, 5.37, 45480}, {1.94, 1582, 0.82, 0.75, 5.23, 46627},
    {1.37, 2034, 0.90, 0.95, 4.51, 33647}, {1.54, 2327, 0.72, 1.09, 4.68, 37320},
    {1.08, 2426, 0.49, 0.92, 4.39, 60888}, {1.65, 2762, 0.71, 0.91, 4.81, 50032},
    {1.29, 2303, 0.95, 1.25, 5.16, 38409}, {1.99, 2494, 1.01, 0.91, 5.99, 53673},
    {1.47, 2610, 0.55, 0.93, 5.19, 50083}, {0.81, 1598, 0.44, 0.78, 4.59, 38647},
    {1.57, 2039, 0.53, 0.86, 5.05, 47777}, {1.58, 2853, 0.71, 0.85, 5.52, 51163},
};

// The averages of one stock on one day.
struct DayScore {
    double fill_back = 0, back = 0, front = 0, fill_front = 0;
    double model_fill = 0, model_back = 0, model_front = 0;
    double spread = 0, queue = 0, outbid = 0, emptied = 0;
};

DayScore score(const std::vector<Event>& events, const QueueStudyConfig& c) {
    QueueStudy study(c);
    for (const Event& e : events) study.on_event(e);
    study.finish();
    if (!study.book().builder().clean()) throw std::runtime_error("the book does not add up");
    double longest = 1, n = 0;
    for (const TestOrder& o : study.orders()) longest = std::max(longest, o.ahead);
    const QueueModel model(model_inputs(study.inputs()), longest);
    DayScore d;
    for (const TestOrder& o : study.orders()) {
        const double filled = o.end == TestOrder::End::Filled, premium = o.half_spread + c.rebate;
        if (o.front) {
            d.fill_front += filled;
            d.front += o.value;
            d.model_front += model.value(0, premium);
            continue;
        }
        ++n;
        d.fill_back += filled;
        d.back += o.value;
        d.outbid += o.end == TestOrder::End::Outbid;
        d.emptied += o.end == TestOrder::End::Emptied;
        d.model_fill += model.fill_chance(o.ahead);
        d.model_back += model.value(o.ahead, premium);
        d.spread += 2 * o.half_spread;
        d.queue += o.ahead;
    }
    if (n == 0) throw std::runtime_error("no test order could be placed");
    for (double* x : {&d.fill_back, &d.back, &d.front, &d.fill_front, &d.model_fill, &d.model_back,
                      &d.model_front, &d.spread, &d.queue, &d.outbid, &d.emptied})
        *x /= n;
    return d;
}

void run(int argc, char** argv) {
    const Options args(argc, argv, {{"out", "results"}, {"orders", "10000"}, {"seed", "1"}});
    if (args.files.empty()) throw std::invalid_argument("name at least one day file");
    QueueStudyConfig config;
    config.orders = args.count("orders");
    std::vector<std::string> symbols, days;
    for (const Paper& p : kPaper) symbols.push_back(p.symbol);

    std::map<std::string, std::vector<DayScore>> scores;
    for (const std::string& path : args.files) {
        days.push_back(day_of(path));
        const DayEvents day = load_day(path, symbols);
        config.seed = args.count("seed") * 1'000 + days.size();
        for (const auto& [symbol, events] : day) {
            const DayScore d = score(events, config);
            scores[symbol].push_back(d);
            std::printf("%s %-4s filled %.3f value back %+.3f front %+.3f queue %.0f\n",
                        days.back().c_str(), symbol.c_str(), d.fill_back, d.back, d.front, d.queue);
        }
    }
    const auto over_days = [&](const std::string& symbol, auto&& f) {
        std::vector<double> v;
        for (const DayScore& d : scores[symbol]) v.push_back(f(d));
        return by_day(v);
    };

    std::vector<ResultRow> rows;
    json curve = json::array();
    const auto add = [&](std::string id, std::string name, std::string metric, std::string unit,
                         json paper, const Moments& m, std::string note) {
        ResultRow r;
        r.id = "queue-" + id;
        r.suite = "queue-position";
        r.name = name;
        r.metric = metric;
        r.unit = unit;
        r.published = std::move(paper);
        r.own = number(m.mean, m.half95(), note);
        r.data = "Nasdaq ITCH, " + join(days);
        r.settings = std::to_string(config.orders) +
                     " moments a day, 10:00 to 15:30, one tiny order at the back and one at the "
                     "front each time, value read 60 s after the fill, rebate 0.3 ticks, error "
                     "bars from the spread between days (each day is one vote)";
        rows.push_back(r);
    };
    const std::string other = "same method, other years: not a repeat of the paper's number";
    for (const Paper& p : kPaper) {
        const std::string s = p.symbol;
        const auto from = [&](const char* where) { return std::string(kSource) + ", " + where; };
        const Moments fill = over_days(s, [](auto& d) { return d.fill_back; });
        const Moments back = over_days(s, [](auto& d) { return d.back; });
        const Moments front = over_days(s, [](auto& d) { return d.front; });
        const Moments gap = over_days(s, [](auto& d) { return d.front - d.back; });
        const Moments model_fill = over_days(s, [](auto& d) { return d.model_fill; });
        const Moments model_back = over_days(s, [](auto& d) { return d.model_back; });
        const Moments model_front = over_days(s, [](auto& d) { return d.model_front; });
        const Moments spread = over_days(s, [](auto& d) { return d.spread; });
        const Moments queue = over_days(s, [](auto& d) { return d.queue; });
        add("fill-back-" + s, s + ", filled from the back", "fill rate", "share of orders",
            published(p.fill, from("Table 3"), kUrl), fill, other);
        add("value-back-" + s, s + ", value at the back", "order value", "ticks",
            published(p.back, from("Table 3"), kUrl), back, other);
        add("value-front-" + s, s + ", value at the front", "order value", "ticks",
            published(p.front, from("Table 3"), kUrl), front, other);
        add("front-minus-back-" + s, s + ", front minus back", "order value", "ticks",
            published(std::round((p.front - p.back) * 100) / 100, from("Table 3, difference"),
                      kUrl),
            gap, gap.mean > gap.half95() ? "the front is worth more" : "too close to zero to tell");
        add("model-back-" + s, s + ", value at the back by the formula", "order value", "ticks",
            published(p.model_back, from("Table 3, formula"), kUrl), model_back,
            "formula with inputs measured on the same days. Our backtest says " +
                json(std::round(back.mean * 1e3) / 1e3).dump());
        add("model-front-" + s, s + ", value at the front by the formula", "order value", "ticks",
            published(p.model_front, from("Table 3, formula"), kUrl), model_front,
            "formula with inputs measured on the same days. Our backtest says " +
                json(std::round(front.mean * 1e3) / 1e3).dump());
        add("spread-" + s, s + ", average spread", "spread", "cents",
            published(p.spread, from("Table 2"), kUrl), spread,
            "at the moments of the test orders");
        json bac;
        if (s == "BAC") {
            Moments q;
            for (const PaperDay& d : kPaperBac) q.add(d.queue);
            bac = published(std::round(q.mean), from("Table 1, average of 22 days"), kUrl);
        }
        add("size-" + s, s + ", shares in front of a new order", "queue size", "shares", bac,
            queue, "at the moments of the test orders");
        curve.push_back({{"symbol", s},
                         {"back", back.mean},
                         {"back_error", back.half95()},
                         {"front", front.mean},
                         {"front_error", front.half95()},
                         {"model_back", model_back.mean},
                         {"model_front", model_front.mean},
                         {"fill_back", fill.mean},
                         {"fill_back_error", fill.half95()},
                         {"model_fill", model_fill.mean},
                         {"fill_front", over_days(s, [](auto& d) { return d.fill_front; }).mean},
                         {"outbid", over_days(s, [](auto& d) { return d.outbid; }).mean},
                         {"emptied", over_days(s, [](auto& d) { return d.emptied; }).mean},
                         {"queue", queue.mean},
                         {"paper_back", p.back},
                         {"paper_front", p.front},
                         {"paper_fill", p.fill}});
    }
    // All five stocks together. A day's luck is shared between stocks too, so first
    // average over the stocks, then over the days.
    std::vector<double> gaps;
    for (std::size_t d = 0; d < days.size(); ++d) {
        double sum = 0;
        for (const Paper& p : kPaper) sum += scores[p.symbol][d].front - scores[p.symbol][d].back;
        gaps.push_back(sum / static_cast<double>(std::size(kPaper)));
    }
    double paper_gap = 0;
    for (const Paper& p : kPaper)
        paper_gap += (p.front - p.back) / static_cast<double>(std::size(kPaper));
    const Moments all = by_day(gaps);
    add("front-minus-back-all", "Five stocks together, front minus back", "order value", "ticks",
        published(std::round(paper_gap * 1e3) / 1e3,
                  std::string(kSource) + ", Table 3, average difference", kUrl),
        all, all.mean > all.half95() ? "the front is worth more" : "too close to zero to tell");

    // The formula itself, fed with the paper's own inputs.
    Moments front;
    for (const PaperDay& d : kPaperBac) {
        QueueModelInputs in;
        in.trades = d.trades;
        in.jumps = d.jumps;
        in.jump_away = d.jump;
        // 1% of 87.9 million shares moves a price of 14.53 dollars by this much.
        in.impact = d.impact * 1e-4 * 14.53 / 0.01 / 879'000;
        in.size = {[](double) { return 0.0; }, [](double) { return 0.0; }, d.size};
        front.add(QueueModel(in, 1, 1).value(0, 0.8));
    }
    ResultRow r;
    r.id = "queue-formula-bac-front";
    r.suite = "queue-position";
    r.name = "The paper's formula with the paper's inputs: BAC, front of the queue";
    r.metric = "order value";
    r.unit = "ticks";
    r.better = "match";
    r.published = published(0.36, std::string(kSource) + ", Table 3, formula", kUrl);
    r.reproduced = number(front.mean, INFINITY, "average over the 22 days of its Table 1");
    r.status = std::abs(front.mean - 0.36) <= 0.01 ? "done" : "missed";
    if (r.status == "missed") r.why = "further than 0.01 ticks from the paper";
    r.data = "Table 1 of the paper";
    r.settings = "premium 0.8 ticks, half of all jumps go away from us, as in the paper";
    rows.push_back(r);
    r.id = "queue-formula-bac-back";
    r.name = "The paper's formula with the paper's inputs: BAC, back of the queue";
    r.published = published(0.14, std::string(kSource) + ", Table 3, formula", kUrl);
    r.reproduced = nullptr;
    r.status = "not_run";
    r.why =
        "The answer depends on how the sizes of cancels are spread out. The paper fits a curve "
        "to them but does not print it.";
    rows.push_back(r);

    write_file(args["out"] + "/queue-position.json", to_json(rows));
    write_file(args["out"] + "/curves/queue-position.json",
               {{"days", days}, {"unit", "ticks"}, {"stocks", curve}});
    std::printf("front minus back, all stocks: %.3f +- %.3f ticks (paper %.3f)\n", all.mean,
                all.half95(), paper_gap);
}
}  // namespace

int main(int argc, char** argv) {
    return run_tool([&] { run(argc, argv); });
}
