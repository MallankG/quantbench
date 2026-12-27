// Prices the published test options, times every method, and writes
//   <out>/option-prices.json, <out>/option-speed.json, <out>/curves/pricer-speed.json
// usage: bench_pricer <results folder>      (scripts/bench_pricer.sh does it all)
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"
#include "qb/commit.hpp"
#include "qb/pricer/batch.hpp"
#include "qb/pricer/price_all.hpp"

namespace {

using namespace qb;
using nlohmann::json;

// ---- Writing results in the format of docs/CONTRACTS.md, section 6

template <class... Values>
std::string text(const char* format, Values... values) {
    char line[400];
    std::snprintf(line, sizeof line, format, values...);
    return line;
}
json run_info(const std::string& settings) {
    char date[16];
    const std::time_t now = std::time(nullptr);
    std::strftime(date, sizeof date, "%Y-%m-%d", std::gmtime(&now));
    return {{"machine", "Shared cloud VM, 4 vCPUs of an Intel Xeon at 2.1 GHz, 15 GB RAM, Linux"},
            {"data", "none: the test defines the option"},
            {"code", kCommit},
            {"settings", settings},
            {"date", date}};
}
json number(std::optional<double> x) { return x ? json(*x) : json(nullptr); }

struct Value {
    double value;
    std::optional<double> error = {};  // half of a 95% interval, empty when exact
};
struct Source {
    const char *name, *url;
};
constexpr Source kPaper{"Longstaff and Schwartz (2001), Table 1",
                        "https://people.math.ethz.ch/~hjfurrer/teaching/"
                        "LongstaffSchwartzAmericanOptionsLeastSquareMonteCarlo.pdf"};
constexpr Source kBenchop{"BENCHOP (2015), problem 1",
                          "https://www.it.uu.se/research/scientific_computing/project/compfin/"
                          "benchop/original/benchop.pdf"};
struct Label {
    std::string id, name, metric = "price", unit = "dollars";
};

// One published number next to ours. `allowed` is the largest gap that is a match.
json compared(const Label& label, const Source& source, Value published, Value ours, double allowed,
              const std::string& note, const std::string& settings) {
    const double gap = std::abs(ours.value - published.value);
    const bool match = gap <= allowed;
    std::printf("%-26s published %-19.15g ours %-19.15g gap %.1e%s\n", label.id.c_str(),
                published.value, ours.value, gap, match ? "" : "  MISSED");
    return {{"id", label.id},
            {"suite", "option-prices"},
            {"name", label.name},
            {"metric", label.metric},
            {"unit", label.unit},
            {"better", "match"},
            {"published",
             {{"value", published.value},
              {"error", number(published.error)},
              {"source", source.name},
              {"url", source.url}}},
            {"reproduced", {{"value", ours.value}, {"error", number(ours.error)}, {"note", note}}},
            {"own", nullptr},
            {"status", match ? "done" : "missed"},
            {"why", match ? "" : text("Off by %.3g, more than the allowed %.3g.", gap, allowed)},
            {"run", run_info(settings)}};
}

// ---- Prices

OptionSpec benchop(OptionType type, ExerciseStyle style, double spot) {
    return {type, style, spot, 100, 0.03, 0, 0.15, 1};
}
OptionSpec benchop_hard(OptionType type, ExerciseStyle style, double spot) {
    return {type, style, spot, 100, 0.1, 0, 0.01, 0.25};
}

void add_paper_prices(json& out) {
    struct Row {
        double spot, vol;
        int years;
        double grid, simulated, std_error;
    };
    const Row rows[] = {{36, .2, 1, 4.478, 4.472, .010}, {36, .2, 2, 4.840, 4.821, .012},
                        {36, .4, 1, 7.101, 7.091, .020}, {36, .4, 2, 8.508, 8.488, .024},
                        {38, .2, 1, 3.250, 3.244, .009}, {38, .2, 2, 3.745, 3.735, .011},
                        {38, .4, 1, 6.148, 6.139, .019}, {38, .4, 2, 7.670, 7.669, .022},
                        {40, .2, 1, 2.314, 2.313, .009}, {40, .2, 2, 2.885, 2.879, .010},
                        {40, .4, 1, 5.312, 5.308, .018}, {40, .4, 2, 6.920, 6.921, .022},
                        {42, .2, 1, 1.617, 1.617, .007}, {42, .2, 2, 2.212, 2.206, .010},
                        {42, .4, 1, 4.582, 4.588, .017}, {42, .4, 2, 6.248, 6.243, .021},
                        {44, .2, 1, 1.110, 1.118, .007}, {44, .2, 2, 1.690, 1.675, .009},
                        {44, .4, 1, 3.948, 3.957, .017}, {44, .4, 2, 5.647, 5.622, .021}};
    int seed = 0;  // one per row, in order, so that the rows are independent
    for (const Row& x : rows) {
        const int dates = 50 * x.years;
        const OptionSpec o{OptionType::Put, ExerciseStyle::American,     x.spot, 40, 0.06, 0,
                           x.vol,           static_cast<double>(x.years)};
        const std::string key = text("%.0f-%.0f-%d", x.spot, 100 * x.vol, x.years);
        const std::string name = text("American put, stock %.0f, volatility %.0f%%, %d year%s",
                                      x.spot, 100 * x.vol, x.years, x.years == 1 ? "" : "s");
        const double fifty = refined_grid_price(o, {1'600, 800 * x.years, dates}).price;
        const double always = refined_grid_price(o, {1'600, 400}).price;
        out.push_back(compared(
            {"ls-grid-" + key, name + ", grid"}, kPaper, {x.grid}, {fifty}, 0.01,
            text("Usable 50 times a year, as in the paper. Usable at any moment: %.4f.", always),
            text("strike 40, rate 6%%, grid of 1,600 prices by %d times, Richardson step",
                 800 * x.years)));
        const LsmPrice s =
            longstaff_schwartz(o, 100'000, dates, static_cast<std::uint64_t>(++seed));
        out.push_back(compared(
            {"ls-simulation-" + key, name + ", simulation"}, kPaper,
            {x.simulated, 1.96 * x.std_error}, {s.price, 1.96 * s.std_error}, 0.03,
            text("Our grid gives %.4f for the same option.", fifty),
            text("strike 40, rate 6%%, 100,000 paths (half of them mirrored), 50 dates a year, a "
                 "constant and three weighted Laguerre polynomials, seed %d",
                 seed)));
    }
}

void add_benchop_prices(json& out) {
    struct Row {
        double spot, price, delta, gamma, vega;
    };
    const Row calls[] = {
        {90, 2.758443856146076, 0.334542751969886, 0.026971755100040, 32.770682446548165},
        {100, 7.485087593912603, 0.608341880846395, 0.025609261020380, 38.413891530570481},
        {110, 14.702019669720769, 0.818694517094515, 0.015975258690289, 28.995094522875153}};
    const std::string setup = "strike 100, rate 3%, volatility 15%, 1 year";
    const std::string hard_setup = "strike 100, rate 10%, volatility 1%, a quarter of a year";
    for (const Row& x : calls) {
        const OptionSpec o = benchop(OptionType::Call, ExerciseStyle::European, x.spot);
        const Greeks g = bs_greeks(o);
        const auto add = [&](const char* what, const char* unit, double published, double ours) {
            out.push_back(compared(
                {text("benchop-call-%s-%.0f", what, x.spot),
                 text("European call, stock %.0f, %s", x.spot, what), what, unit},
                kBenchop, {published}, {ours}, 1e-10 * published, "Black-Scholes formula", setup));
        };
        add("price", "dollars", x.price, bs_price(o));
        add("delta", "dollars per dollar", x.delta, g.delta);
        add("gamma", "delta per dollar", x.gamma, g.gamma);
        add("vega", "dollars per 1.00 of volatility", x.vega, g.vega);
    }
    const GridSize fine{1'600, 800};
    const double puts[][2] = {
        {90, 10.726486710094511}, {100, 4.820608184813253}, {110, 1.828207584020458}};
    for (const auto& [spot, published] : puts) {
        const OptionSpec o = benchop(OptionType::Put, ExerciseStyle::American, spot);
        out.push_back(
            compared({text("benchop-put-%.0f", spot), text("American put, stock %.0f", spot)},
                     kBenchop, {published}, {refined_grid_price(o, fine).price}, 1e-4 * published,
                     "Grid. BENCHOP asks for a relative error below 1e-4. QuantLib's "
                     "high-precision engine gives our value, not BENCHOP's, in the digits "
                     "where the two differ (scripts/check_quantlib.py).",
                     setup + ", grid of 1,600 prices by 800 times, Richardson step"));
    }
    const double hard[][3] = {{97, 0.033913177006141, 3.000000000000682},
                              {98, 0.512978189232598, 2.000000000010786},
                              {99, 1.469203342553328, 1.000000000010715}};
    for (const auto& [spot, call, put] : hard) {
        out.push_back(
            compared({text("benchop-hard-call-%.0f", spot),
                      text("European call with 1%% volatility, stock %.0f", spot)},
                     kBenchop, {call},
                     {bs_price(benchop_hard(OptionType::Call, ExerciseStyle::European, spot))},
                     1e-10 * call, "Black-Scholes formula", hard_setup));
        const OptionSpec o = benchop_hard(OptionType::Put, ExerciseStyle::American, spot);
        out.push_back(compared({text("benchop-hard-put-%.0f", spot),
                                text("American put with 1%% volatility, stock %.0f", spot)},
                               kBenchop, {put}, {refined_grid_price(o, fine).price}, 1e-4 * put,
                               "Grid. The best choice is to use the option at once.", hard_setup));
    }
}

// ---- Speed

double micros_since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start)
        .count();
}
double median(std::vector<double> v) {
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}
volatile double g_keep;  // makes the compiler believe that every result is used

// The middle of several repeats: one interruption by another program cannot move it.
template <class F>
double median_micros(F&& f) {
    std::vector<double> times;
    double total = 0;
    while (times.size() < 5 || (total < 30'000 && times.size() < 2'001)) {
        const auto start = std::chrono::steady_clock::now();
        g_keep = f();
        times.push_back(micros_since(start));
        total += times.back();
    }
    return median(std::move(times));
}

constexpr double kGoal = 1e-4;  // the relative error that BENCHOP asks for
constexpr int kSeeds = 16;
using Prices = std::array<double, 3>;  // at stock 90, 100 and 110

struct Point {
    double micros, rel_error;
    std::string setting;
};
struct Contest {
    std::string id, method;
    std::vector<Point> points;
};

double worst_error(const std::vector<Prices>& runs, const Prices& truth) {
    double worst = 0;
    for (std::size_t i = 0; i < truth.size(); ++i) {
        double squares = 0;
        for (const Prices& p : runs) squares += std::pow(p[i] / truth[i] - 1, 2);
        worst = std::max(worst, std::sqrt(squares / static_cast<double>(runs.size())));
    }
    return worst;
}

// The job is BENCHOP's: one option at three stock prices, and the worst relative error
// of the three counts. A simulation runs with 16 seeds and its error is the root of the
// average squared error, so that a lucky seed cannot win.
class Job {
public:
    explicit Job(ExerciseStyle style)
        : style_(style),
          type_(style == ExerciseStyle::American ? OptionType::Put : OptionType::Call) {
        truth_ = each([&](const OptionSpec& o) {
            return american() ? refined_grid_price(o, {4'800, 2'400}).price : bs_price(o);
        });
    }
    bool american() const { return style_ == ExerciseStyle::American; }
    const char* option() const { return american() ? "American put" : "European call"; }
    OptionSpec at(double spot) const { return benchop(type_, style_, spot); }

    template <class Price>
    Prices each(Price&& price) const {
        return {price(at(90)), price(at(100)), price(at(110))};
    }
    template <class Run>
    Point exact(std::string setting, Run&& run) const {
        return {median_micros([&] { return run()[0]; }), worst_error({run()}, truth_),
                std::move(setting)};
    }
    template <class Price>
    Point simulated(std::string setting, Price&& price) const {
        std::vector<Prices> runs;
        std::vector<double> times;
        for (std::uint64_t seed = 1; seed <= kSeeds; ++seed) {
            const auto start = std::chrono::steady_clock::now();
            runs.push_back(each([&](const OptionSpec& o) { return price(o, seed); }));
            times.push_back(micros_since(start));
        }
        return {median(std::move(times)), worst_error(runs, truth_), std::move(setting)};
    }

private:
    ExerciseStyle style_;
    OptionType type_;
    Prices truth_{};
};

int next_size(int n) { return n % 3 == 0 ? n / 3 * 4 : n / 2 * 3; }  // 12, 16, 24, 32, 48, 64...

std::vector<Contest> run_contests(const Job& job) {
    std::vector<Contest> all;
    if (!job.american())
        all.push_back({"formula", "Black-Scholes formula", {job.exact("exact", [&] {
                           return job.each([](const OptionSpec& o) { return bs_price(o); });
                       })}});

    for (const auto kind : {TreeKind::LeisenReimer, TreeKind::Crr}) {
        const bool lr = kind == TreeKind::LeisenReimer;
        Contest c{lr ? "tree-lr" : "tree-crr",
                  lr ? "Tree, Leisen-Reimer" : "Tree, Cox-Ross-Rubinstein",
                  {}};
        // Only the first of the two on a European option is second order and done early.
        const int most = lr && !job.american() ? 1'600 : 16'000;
        for (int n = 12; n <= most; n = next_size(n))  // Leisen-Reimer rounds up to odd
            c.points.push_back(job.exact(text("%d steps", lr ? n | 1 : n), [&] {
                return job.each([&](const OptionSpec& o) { return tree_price(o, n, kind).price; });
            }));
        all.push_back(std::move(c));
    }

    Contest grid{"grid", "Finite differences", {}};
    for (int n = 24; n <= 3'072; n = next_size(n))
        grid.points.push_back(job.exact(text("%d prices by %d times", n, n / 4), [&] {
            const PriceGrid g(job.at(100), {n, n / 4});  // one solve holds all three answers
            return Prices{g.at(90).price, g.at(100).price, g.at(110).price};
        }));
    all.push_back(std::move(grid));

    if (job.american()) {
        Contest c{"lsm", "Longstaff-Schwartz", {}};
        for (const int dates : {50, 200})
            for (std::uint64_t paths = 2'500; paths <= (dates == 50 ? 160'000U : 40'000U);
                 paths *= 4)
                c.points.push_back(
                    job.simulated(text("%.0f paths, %d dates", static_cast<double>(paths), dates),
                                  [&](const OptionSpec& o, std::uint64_t seed) {
                                      return longstaff_schwartz(o, paths, dates, seed).price;
                                  }));
        all.push_back(std::move(c));
    } else {
        Contest c{"monte-carlo", "Monte Carlo", {}};
        for (std::uint64_t paths = 1'000; paths <= 32'000'000; paths *= 2)
            c.points.push_back(job.simulated(text("%.0f paths", static_cast<double>(paths)),
                                             [&](const OptionSpec& o, std::uint64_t seed) {
                                                 return mc_european(o, paths, seed).price;
                                             }));
        all.push_back(std::move(c));
    }
    return all;
}

json speed_row(const Label& label, const char* better, const char* column, double ours,
               const std::string& note, const std::string& why, const std::string& settings) {
    json row = {{"id", label.id},       {"suite", "option-speed"},
                {"name", label.name},   {"metric", label.metric},
                {"unit", label.unit},   {"better", better},
                {"published", nullptr}, {"reproduced", nullptr},
                {"own", nullptr},       {"status", why.empty() ? "done" : "missed"},
                {"why", why},           {"run", run_info(settings)}};
    row[column] = {{"value", ours}, {"error", nullptr}, {"note", note}};
    return row;
}

json goal_row(const Contest& c, const Job& job) {
    const std::string id = c.id + (job.american() ? "-put" : "-call");
    const std::string name = c.method + ", " + job.option();
    const std::string setup =
        "BENCHOP problem 1: strike 100, rate 3%, volatility 15%, 1 year, stock 90, 100 and 110 "
        "together, the worst error counts";
    // The first setting from which on every finer one also meets the goal. The first hit
    // alone could be luck: a tree's error changes sign, so it passes through zero.
    const Point* best = nullptr;
    for (std::size_t i = c.points.size(); i-- > 0 && c.points[i].rel_error <= kGoal;)
        best = &c.points[i];
    if (best != nullptr) {
        std::printf("%-18s %11.1f us, error %.1e, %s\n", id.c_str(), best->micros, best->rel_error,
                    best->setting.c_str());
        return speed_row(
            {"time-to-goal-" + id, name, "time to a relative error of 0.01%", "microseconds"},
            "lower", "reproduced", best->micros,
            text("%s, relative error %.1e", best->setting.c_str(), best->rel_error), "", setup);
    }
    const auto by_error = [](const Point& a, const Point& b) { return a.rel_error < b.rel_error; };
    const Point& closest = *std::min_element(c.points.begin(), c.points.end(), by_error);
    std::printf("%-18s goal not reached, best error %.1e in %.0f us, %s\n", id.c_str(),
                closest.rel_error, closest.micros, closest.setting.c_str());
    return speed_row({"closest-" + id, name, "smallest relative error reached", "fraction"},
                     "lower", "reproduced", closest.rel_error,
                     text("%s, %.0f microseconds", closest.setting.c_str(), closest.micros),
                     text("The goal of 1e-4 was not reached; the best error was %.1e. The option "
                          "can be used on a "
                          "limited number of dates only, the rule for early use is not perfect, "
                          "and the random part "
                          "halves only with four times the paths.",
                          closest.rel_error),
                     setup + ", root mean square over 16 seeds");
}

// ---- All slopes from the tape against nudging each input

// The same paths as mc_greeks(), on plain numbers.
double asian_paths(const OptionSpec& o, int dates, std::uint64_t pairs) {
    const AsianPath<double> path(o, dates, o.spot, o.rate, o.dividend, o.vol, o.years);
    Random random(1);
    std::vector<double> z(static_cast<std::size_t>(dates));
    double sum = 0;
    for (std::uint64_t i = 0; i < pairs; ++i) {
        for (double& x : z) x = random.normal();
        sum += path.payoff(z.data(), 1) + path.payoff(z.data(), -1);
    }
    return sum;
}
// The price and five slopes, moving one input at a time both ways: 11 prices.
template <class Price>
double nudge_all(const OptionSpec& o, Price&& price) {
    double sum = price(o);
    for (double OptionSpec::*field : {&OptionSpec::spot, &OptionSpec::rate, &OptionSpec::dividend,
                                      &OptionSpec::vol, &OptionSpec::years}) {
        OptionSpec up = o, down = o;
        up.*field *= 1 + 1e-4;
        down.*field *= 1 - 1e-4;
        sum += price(up) - price(down);
    }
    return sum;
}
double formula_tape(const OptionSpec& o) {
    Tape tape;
    const Var spot = tape.input(o.spot), rate = tape.input(o.rate),
              dividend = tape.input(o.dividend);
    const Var vol = tape.input(o.vol), years = tape.input(o.years);
    const std::size_t inputs = tape.mark();
    tape.sweep(black_scholes(o.sign(), spot, o.strike, rate, dividend, vol, years), inputs);
    return tape.slope(spot) + tape.slope(rate) + tape.slope(dividend) + tape.slope(vol) +
           tape.slope(years);
}

void add_greek_speed(json& out) {
    const OptionSpec o{OptionType::Call, ExerciseStyle::European, 100, 100, 0.03, 0.01, 0.2, 1};
    const auto add = [&](const char* id, const char* name, double micros, double one_price,
                         const char* settings) {
        std::printf("%-26s %10.3f us, %.1f times one price\n", id, micros, micros / one_price);
        out.push_back(speed_row(
            {id, name, "time for a price and five slopes", "microseconds"}, "lower", "own", micros,
            text("%.1f times the time of one price", micros / one_price), "", settings));
    };
    constexpr int kRepeat = 1'000;  // one formula call is too short for the clock
    const auto many = [&](auto f) {
        const auto all = [&] {
            double sum = 0;
            OptionSpec x = o;
            for (int i = 0; i < kRepeat; ++i) {
                x.spot = 90 + 0.02 * i;
                sum += f(x);
            }
            return sum;
        };
        return median_micros(all) / kRepeat;
    };
    const double formula = many([](const OptionSpec& x) { return bs_price(x); });
    add("greeks-formula-tape", "Slopes of the formula, automatic", many(formula_tape), formula,
        "one European call");
    add("greeks-formula-nudge", "Slopes of the formula, by nudging inputs",
        many([](const OptionSpec& x) { return nudge_all(x, bs_price); }), formula,
        "one European call");

    constexpr std::uint64_t kPaths = 32'000;
    constexpr int kDates = 50;
    const char* settings = "average-price call, 50 dates, 32,000 paths";
    const auto simulate = [](const OptionSpec& x) { return asian_paths(x, kDates, kPaths / 2); };
    const double one = median_micros([&] { return simulate(o); });
    add("greeks-simulation-tape", "Slopes of a simulated average-price call, automatic",
        median_micros([&] { return mc_greeks(o, kDates, kPaths, 1).price; }), one, settings);
    add("greeks-simulation-nudge", "Slopes of a simulated average-price call, by nudging inputs",
        median_micros([&] { return nudge_all(o, simulate); }), one, settings);
}

// ---- Four options at once against one at a time

void add_batch_speed(json& out) {
    constexpr std::size_t kOptions = 10'000;
    Random r(1);
    OptionBatch b;
    for (std::size_t i = 0; i < kOptions; ++i)
        b.add({r.uniform() < 0.5 ? OptionType::Put : OptionType::Call, ExerciseStyle::European, 100,
               70 + 60 * r.uniform(), 0.08 * r.uniform(), 0.05 * r.uniform(),
               0.1 + 0.6 * r.uniform(), 0.1 + 2 * r.uniform()});
    std::vector<double> price(kOptions), result(kOptions);
    price_batch_scalar(b, price);
    const auto add = [&](const char* id, const char* name, double micros, double scalar) {
        const double rate = kOptions / micros;
        std::printf("%-26s %6.1f million a second, %.1f times scalar\n", id, rate, scalar / micros);
        out.push_back(speed_row({id, name, "options a second, one thread", "million a second"},
                                "higher", "own", rate,
                                text("%.1f times the scalar version", scalar / micros), "",
                                "10,000 random European options"));
    };
    const auto time = [&](auto f) {
        return median_micros([&] {
            f();
            return result[7];
        });
    };
    const double p1 = time([&] { price_batch_scalar(b, result); });
    const double p4 = time([&] { price_batch(b, result); });
    const double v1 = time([&] { implied_vol_batch_scalar(b, price, result); });
    const double v4 = time([&] { implied_vol_batch(b, price, result); });
    add("batch-price-scalar", "Price a list, one at a time", p1, p1);
    add("batch-price-simd", "Price a list, four at a time (AVX2)", p4, p1);
    add("batch-vol-scalar", "Implied volatility of a list, one at a time", v1, v1);
    add("batch-vol-simd", "Implied volatility of a list, four at a time (AVX2)", v4, v1);
}

void write(const std::filesystem::path& path, const json& j) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream file(path);
    file << j.dump(1) << "\n";
    if (!file) throw std::runtime_error("cannot write " + path.string());
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: bench_pricer <results folder>\n");
        return 2;
    }
    const std::filesystem::path out = argv[1];
    json prices = json::array();
    add_paper_prices(prices);
    add_benchop_prices(prices);
    write(out / "option-prices.json", prices);

    json speed = json::array(), curve = json::array();
    for (const auto style : {ExerciseStyle::European, ExerciseStyle::American}) {
        const Job job(style);
        for (const Contest& c : run_contests(job)) {
            speed.push_back(goal_row(c, job));
            for (const Point& p : c.points)
                curve.push_back({{"method", c.method},
                                 {"option", job.option()},
                                 {"micros", p.micros},
                                 {"rel_error", p.rel_error},
                                 {"setting", p.setting}});
        }
    }
    add_greek_speed(speed);
    add_batch_speed(speed);
    write(out / "option-speed.json", speed);
    write(out / "curves" / "pricer-speed.json", curve);
    return 0;
}
