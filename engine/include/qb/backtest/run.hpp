#pragma once
// The front door for the server, the research assistant and the command line tools:
// a checked request in, a result out. Many runs in parallel at the end of the file.
#include <atomic>
#include <chrono>
#include <functional>
#include <stdexcept>
#include <thread>

#include "nlohmann/json.hpp"
#include "qb/backtest/backtester.hpp"

namespace qb::backtest {

using nlohmann::json;

struct BadRequest : std::runtime_error {  // becomes HTTP 400
    BadRequest(std::string c, const std::string& message)
        : std::runtime_error(message), code(std::move(c)) {}
    std::string code;
};

struct BacktestRequest {
    std::string day, symbol;  // for the caller's own lookup; a run only sees its events
    std::string strategy = "maker";
    // Settings of the strategies. Money is in dollars, as everywhere outside the engine.
    int quote_qty = 100;
    int max_position = 1'000;
    double half_spread = 0.005;     // maker, maker_ofi: distance from the fair price
    double skew_per_100 = 0.001;    // maker, maker_ofi: shift per 100 shares held
    double signal_move = 0.002;     // maker_ofi: predicted move for one queue of extra buying
    double signal_half_life = 1.0;  // maker_ofi: seconds
    double gamma = 0.01;            // avellaneda_stoikov: dislike of risk, per 100 shares
    double sigma = 0;               // avellaneda_stoikov: dollars in one second; 0 = learn it
    double k = 0;                   // avellaneda_stoikov: per dollar; 0 = learn it

    double latency_us = 100;
    // Our assumption, not a price list: a small trader pays a broker more than the
    // exchange gives back for posting orders. A negative fee is money paid to us.
    double fee_per_share = 0.001;        // when somebody trades with our quote
    double taker_fee_per_share = 0.004;  // when we close the position at the end
    FillRule fill_rule = FillRule::Queue;
    std::string from = "09:31", to = "15:55";

    static BacktestRequest from_json(const json& j);
    json to_json() const;
    SessionConfig session() const;  // throws BadRequest
};

struct BacktestResult {
    BacktestRequest request;
    std::int64_t gross = 0;                          // 1/10000 dollar, before fees
    double pnl_before = 0, pnl_after = 0, fees = 0;  // dollars
    std::int64_t left_over = 0;  // shares that could not be closed; valued at the mid price
    OrderDesk::Stats stats;
    std::vector<CurvePoint> curve;
    std::vector<Fill> fills;  // all of them; to_json shows the first 200
    std::uint64_t events = 0, hash = 0;
    double micros = 0;

    double fees_of(const CurvePoint& p) const {
        return static_cast<double>(p.passive_shares) * request.fee_per_share +
               static_cast<double>(p.closing_shares) * request.taker_fee_per_share;
    }
    json to_json() const;
};

inline constexpr const char* kCaveat =
    "This is a test on past data, not a promise. Nobody in the past could react to our orders, "
    "and hidden orders are only partly known, so real fills would differ. Keep orders small.";

// ---------------------------------------------------------------------------

namespace detail {

struct NumberField {
    const char* name;
    double BacktestRequest::*value;
    double min, max;
};
inline constexpr NumberField kParams[] = {
    {"half_spread", &BacktestRequest::half_spread, 0, 100},
    {"skew_per_100", &BacktestRequest::skew_per_100, 0, 100},
    {"signal_move", &BacktestRequest::signal_move, -10, 10},
    {"signal_half_life", &BacktestRequest::signal_half_life, 0.001, 3'600},
    {"gamma", &BacktestRequest::gamma, 1e-9, 1'000},
    {"sigma", &BacktestRequest::sigma, 0, 100},
    {"k", &BacktestRequest::k, 0, 1e6},
};
inline constexpr NumberField kTop[] = {
    {"latency_us", &BacktestRequest::latency_us, 0, 10e6},
    {"fee_per_share", &BacktestRequest::fee_per_share, -0.01, 0.1},
    {"taker_fee_per_share", &BacktestRequest::taker_fee_per_share, -0.01, 0.1},
};
struct CountField {
    const char* name;
    int BacktestRequest::*value;
    int min, max;
};
inline constexpr CountField kCounts[] = {
    {"quote_qty", &BacktestRequest::quote_qty, 1, 10'000},
    {"max_position", &BacktestRequest::max_position, 1, 100'000},
};

inline std::string text(const json& j, const char* name) {
    if (!j.is_string() || j.get_ref<const std::string&>().size() > 64)
        throw BadRequest("bad_value", std::string(name) + " must be a short text");
    return j.get<std::string>();
}
inline double number(const json& j, const char* name, double min, double max) {
    const double v = j.is_number() ? j.get<double>() : std::nan("");
    if (!(v >= min && v <= max))
        throw BadRequest("bad_value", std::string(name) + " must be a number from " +
                                          json(min).dump() + " to " + json(max).dump());
    return v;
}
inline void check_strategy(const std::string& s) {
    if (s != "maker" && s != "maker_ofi" && s != "avellaneda_stoikov")
        throw BadRequest("unknown_strategy",
                         "strategy must be maker, maker_ofi or avellaneda_stoikov");
}

}  // namespace detail

inline BacktestRequest BacktestRequest::from_json(const json& j) {
    if (!j.is_object()) throw BadRequest("bad_request", "the body must be a JSON object");
    BacktestRequest r;
    const auto set_number = [&r](const auto& fields, const std::string& key, const json& v) {
        for (const auto& f : fields) {
            if (key != f.name) continue;
            r.*f.value = detail::number(v, f.name, f.min, f.max);
            return true;
        }
        return false;
    };
    const auto set_param = [&](const std::string& key, const json& v) {
        for (const auto& f : detail::kCounts) {
            if (key != f.name) continue;
            const double n = detail::number(v, f.name, f.min, f.max);
            if (n != std::floor(n)) throw BadRequest("bad_value", key + " must be a whole number");
            r.*f.value = static_cast<int>(n);
            return true;
        }
        return set_number(detail::kParams, key, v);
    };
    for (const auto& [key, v] : j.items()) {
        if (key == "day") r.day = detail::text(v, "day");
        else if (key == "symbol") r.symbol = detail::text(v, "symbol");
        else if (key == "strategy") r.strategy = detail::text(v, "strategy");
        else if (key == "from") r.from = detail::text(v, "from");
        else if (key == "to") r.to = detail::text(v, "to");
        else if (key == "fill_rule") {
            const std::string rule = detail::text(v, "fill_rule");
            if (rule != "queue" && rule != "strict")
                throw BadRequest("bad_value", "fill_rule must be queue or strict");
            r.fill_rule = rule == "queue" ? FillRule::Queue : FillRule::Strict;
        } else if (key == "params") {
            if (!v.is_object()) throw BadRequest("bad_value", "params must be a JSON object");
            for (const auto& [name, value] : v.items()) {
                if (set_param(name, value)) continue;
                std::string known;
                for (const auto& f : detail::kCounts) known += std::string(f.name) + ", ";
                for (const auto& f : detail::kParams) known += std::string(f.name) + ", ";
                known.resize(known.size() - 2);
                throw BadRequest("unknown_param",
                                 "no param '" + name.substr(0, 40) + "'. Choose from: " + known);
            }
        } else if (!set_number(detail::kTop, key, v)) {
            throw BadRequest("unknown_field", "no field '" + key.substr(0, 40) + "'");
        }
    }
    detail::check_strategy(r.strategy);
    (void)r.session();  // checks the times
    return r;
}

inline json BacktestRequest::to_json() const {
    json params;
    for (const auto& f : detail::kCounts) params[f.name] = this->*f.value;
    for (const auto& f : detail::kParams) params[f.name] = this->*f.value;
    json j{{"day", day},
           {"symbol", symbol},
           {"strategy", strategy},
           {"from", from},
           {"to", to},
           {"params", params},
           {"fill_rule", fill_rule == FillRule::Queue ? "queue" : "strict"}};
    for (const auto& f : detail::kTop) j[f.name] = this->*f.value;
    return j;
}

inline SessionConfig BacktestRequest::session() const {
    SessionConfig c;
    if (!parse_time(from, c.from) || !parse_time(to, c.to) || c.from >= c.to)
        throw BadRequest("bad_time", "from and to must be times such as 09:31, from before to");
    c.rule = fill_rule;
    c.desk.latency_ns = static_cast<std::uint64_t>(latency_us * 1'000);
    // The limits stand on their own: a strategy that forgets its maximum runs into them.
    // Both quotes and a replace on its way can be open at the same time.
    c.desk.risk.max_order_qty = static_cast<Qty>(quote_qty);
    c.desk.risk.max_position = std::int64_t{max_position} + 2 * std::int64_t{quote_qty};
    c.desk.risk.collar = 20'000;
    return c;
}

template <class S>
BacktestResult collect(const BacktestRequest& r, const Session<S>& s) {
    BacktestResult out;
    out.request = r;
    out.curve = s.curve();
    out.stats = s.desk().stats();
    out.fills = s.desk().fills();
    out.hash = s.desk().hash();
    const CurvePoint& last = out.curve.back();
    out.gross = last.value;
    out.left_over = last.position;
    out.pnl_before = static_cast<double>(last.value) / 10'000;
    out.fees = out.fees_of(last);
    out.pnl_after = out.pnl_before - out.fees;
    return out;
}

// Runs any strategy. `scan(f)` must call f(const Event&) for one stock's day, in order.
template <class Scan, Strategy S>
BacktestResult run_strategy(Scan&& scan, const BacktestRequest& r, S strategy) {
    const auto start = std::chrono::steady_clock::now();
    Backtester<S> b(r.session(), std::move(strategy));
    std::uint64_t events = 0;
    scan([&](const Event& e) {
        b.on_event(e);
        ++events;
    });
    b.finish();
    if (!b.book().builder().clean())
        throw std::runtime_error("the events of this day do not add up to a book");
    BacktestResult out = collect(r, b.session());
    out.events = events;
    out.micros =
        std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
    return out;
}

inline le::MakerParams maker_params(const BacktestRequest& r) {
    const auto price = [](double dollars) {
        return static_cast<Price>(std::lround(dollars * 10'000));
    };
    return {.quote_qty = static_cast<Qty>(r.quote_qty),
            .half_spread = price(r.half_spread),
            .skew_per_100 = price(r.skew_per_100),
            .max_position = r.max_position};
}

// Calls f(strategy) with the strategy that the request names.
template <class F>
auto with_strategy(const BacktestRequest& r, F&& f) {
    detail::check_strategy(r.strategy);
    if (r.strategy == "maker") return f(Maker(maker_params(r)));
    if (r.strategy == "maker_ofi")
        return f(MakerWithSignal(maker_params(r),
                                 OrderFlowSignal(r.signal_move * 10'000, r.signal_half_life)));
    AvellanedaStoikovParams p;
    p.quote_qty = static_cast<Qty>(r.quote_qty);
    p.max_position = r.max_position;
    p.gamma = r.gamma;
    p.sigma = r.sigma;
    p.k = r.k;
    p.end = r.session().to;
    return f(AvellanedaStoikovMaker(p));
}

template <class Scan>
BacktestResult run_backtest(Scan&& scan, const BacktestRequest& r) {
    return with_strategy(r, [&](auto strategy) {
        return run_strategy(std::forward<Scan>(scan), r, std::move(strategy));
    });
}

inline json BacktestResult::to_json() const {
    const auto cents = [](double dollars) { return std::round(dollars * 10'000) / 10'000; };
    const auto dollars = [](Price p) { return p / 10'000.0; };
    json points = json::array(), shown = json::array(), causes, risk;
    // The session keeps about 500 points, so this is under the promised 600.
    for (const CurvePoint& p : curve) {
        const double before = static_cast<double>(p.value) / 10'000;
        points.push_back({{"t", format_time(p.ts)},
                          {"before", cents(before)},
                          {"after", cents(before - fees_of(p))},
                          {"position", p.position},
                          {"mid", dollars(p.mid)}});
    }
    for (std::size_t i = 0; i < std::min<std::size_t>(fills.size(), 200); ++i) {
        const Fill& f = fills[i];
        shown.push_back({{"t", format_time(f.ts, true)},
                         {"side", f.side == Side::Buy ? "buy" : "sell"},
                         {"price", dollars(f.price)},
                         {"qty", f.qty},
                         {"cause", cause_name(f.cause)}});
    }
    for (std::size_t i = 0; i < kCauses; ++i)
        causes[cause_name(static_cast<Cause>(i))] = stats.by_cause[i];
    std::uint64_t blocked = 0;
    for (std::size_t i = 1; i < le::kRiskResults; ++i) {
        risk[le::risk_name(static_cast<le::RiskResult>(i))] = stats.risk[i];
        blocked += stats.risk[i];
    }
    char print[17];
    std::snprintf(print, sizeof print, "%016llx", static_cast<unsigned long long>(hash));
    return {{"summary",
             {{"pnl_before", cents(pnl_before)},
              {"pnl_after", cents(pnl_after)},
              {"fees", cents(fees)},
              {"fills", stats.fills},
              {"shares", stats.passive_shares + stats.closing_shares},
              {"closing_shares", stats.closing_shares},
              {"left_over", left_over},
              {"max_position", stats.max_position},
              {"requests", stats.requests},
              {"rejected", blocked + stats.refused},
              {"refused_by_exchange", stats.refused},
              {"too_late", stats.too_late},
              {"blocked_by_risk", risk},
              {"shares_by_cause", causes}}},
            {"curve", points},
            {"fills", shown},
            {"hash", print},
            {"micros", std::round(micros)},
            {"events", events},
            {"request", request.to_json()},
            {"caveat", kCaveat}};
}

// Calls job(0) .. job(n-1), each once, on `threads` threads. The first exception is
// thrown again here, after all threads have stopped.
inline void run_parallel(std::size_t n, unsigned threads,
                         const std::function<void(std::size_t)>& job) {
    std::atomic<std::size_t> next{0};
    std::atomic<bool> failed{false};
    std::exception_ptr error;
    const auto work = [&] {
        for (std::size_t i; !failed && (i = next++) < n;) {
            try {
                job(i);
            } catch (...) {
                if (!failed.exchange(true)) error = std::current_exception();
            }
        }
    };
    {
        std::vector<std::jthread> pool;
        for (unsigned t = 1; t < std::max(threads, 1U); ++t) pool.emplace_back(work);
        work();
    }
    if (error) std::rethrow_exception(error);
}

// Many independent runs. `scan_for(request)` gives the scan of that request's stock and
// day; it may be called from several threads, so it must only read shared data. Every
// run has its own book (about 30 MB), so threads cost memory as well.
template <class ScanFor>
std::vector<BacktestResult> sweep(const std::vector<BacktestRequest>& requests, ScanFor&& scan_for,
                                  unsigned threads) {
    std::vector<BacktestResult> out(requests.size());
    run_parallel(requests.size(), threads,
                 [&](std::size_t i) { out[i] = run_backtest(scan_for(requests[i]), requests[i]); });
    return out;
}

}  // namespace qb::backtest
