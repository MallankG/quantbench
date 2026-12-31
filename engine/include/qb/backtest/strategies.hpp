#pragma once
// What to quote. A strategy sees every event of the past up to now and answers with
// the two quotes it would like to have. Sending, waiting and risk are not its job.
//
// Every machine must come to the same quotes, so there is no std::exp or std::log here.
#include <cmath>
#include <concepts>

#include "qb/backtest/desk.hpp"
#include "qb/common/portable_math.hpp"

namespace qb::backtest {

struct View {  // the market as the strategy may see it, without our own orders
    std::uint64_t ts;
    le::Bbo bbo;
    std::int64_t position;
    bool trading;               // false during an auction or a halt
    Price trade_price;          // what this event traded at, 0 when it was no trade
    const BookBuilder& market;  // the full book
};

template <class S>
concept Strategy = requires(S s, const Event& e, const View& v) {
    s.on_event(e, v);  // after the book has taken in the event
    { s.quotes(v) } -> std::same_as<le::Quotes>;
};

// Predicts the next price move in price units (1/10000 dollar), positive = up. Called
// once for every event, after the book has taken it in. A neural network fits here too.
template <class S>
concept Signal = requires(S s, const Event& e, const BookBuilder& market) {
    { s(e, market) } -> std::convertible_to<double>;
};

// Keeps quotes that were worked out from a moved price from trading at once.
inline le::Quotes behind_market(le::Quotes q, const le::Bbo& b) noexcept {
    q.bid = static_cast<Price>(std::min<std::int64_t>(q.bid, le::floor_to_penny(b.ask - 1)));
    q.ask = static_cast<Price>(std::max<std::int64_t>(q.ask, le::ceil_to_penny(b.bid + 1)));
    return q;
}

// LatencyEngine's market maker, unchanged.
class Maker {
public:
    explicit Maker(const le::MakerParams& p) : params_(p) {}
    void on_event(const Event&, const View&) {}
    le::Quotes quotes(const View& v) const { return le::make_quotes(v.bbo, v.position, params_); }

private:
    le::MakerParams params_;
};

// The same maker, with its idea of the fair price moved by a prediction. Moving both
// best prices moves the fair price by exactly that much, so make_quotes stays as it is.
template <Signal S>
class MakerWithSignal {
public:
    MakerWithSignal(const le::MakerParams& p, S signal) : params_(p), signal_(std::move(signal)) {}

    void on_event(const Event& e, const View& v) { move_ = signal_(e, v.market); }
    le::Quotes quotes(const View& v) const {
        // A prediction of more than 1% is a broken signal. Do not follow it.
        const double limit = v.bbo.bid * 0.01;
        if (!std::isfinite(move_) || std::abs(move_) > limit) return {};
        const auto move = static_cast<Price>(std::lround(move_));
        le::Bbo moved = v.bbo;
        moved.bid += move;
        moved.ask += move;
        return behind_market(le::make_quotes(moved, v.position, params_), v.bbo);
    }
    const S& signal() const noexcept { return signal_; }

private:
    le::MakerParams params_;
    S signal_;
    double move_ = 0;
};

// Order flow imbalance at the best prices (Cont, Kukanov and Stoikov): shares that
// buyers added minus shares that sellers added, where a better price counts as adding
// the whole new queue. Old flow fades away with a half-life. The sum is divided by the
// usual size at the best price, so that `coefficient` means the same for every stock:
// the move, in price units, for one typical queue of extra buying.
class OrderFlowSignal {
public:
    explicit OrderFlowSignal(double coefficient, double half_life_seconds = 1.0)
        : coefficient_(coefficient), rate_(portable::kLn2 / (half_life_seconds * 1e9)) {}

    double operator()(const Event& e, const BookBuilder& market) {
        const le::Bbo now = market.bbo();
        flow_ *= portable::exp(-rate_ * static_cast<double>(e.ts - last_ts_));
        last_ts_ = e.ts;
        if (!(now == last_) && now.two_sided()) {
            if (last_.two_sided()) {
                flow_ += added(last_, now);
                const double size = 0.5 * static_cast<double>(now.bid_qty + now.ask_qty);
                typical_ += (size - typical_) / 256;
            } else {
                typical_ = 0.5 * static_cast<double>(now.bid_qty + now.ask_qty);
            }
            last_ = now;
        }
        return typical_ > 0 ? coefficient_ * flow_ / typical_ : 0.0;
    }
    static double added(const le::Bbo& was, const le::Bbo& now) noexcept {
        const auto d = [](std::uint64_t q) { return static_cast<double>(q); };
        double flow = 0;
        if (now.bid >= was.bid) flow += d(now.bid_qty);
        if (now.bid <= was.bid) flow -= d(was.bid_qty);
        if (now.ask <= was.ask) flow -= d(now.ask_qty);
        if (now.ask >= was.ask) flow += d(was.ask_qty);
        return flow;
    }

private:
    double coefficient_, rate_;
    double flow_ = 0, typical_ = 0;
    le::Bbo last_;
    std::uint64_t last_ts_ = 0;
};

// Avellaneda and Stoikov (2008), equations 29 and 30.
//   centre      = mid price - inventory * gamma * variance * time left
//   whole width = gamma * variance * time left + (2 / gamma) * ln(1 + gamma / k)
// `k` says how fast fills get rarer when we quote further away.
struct AvellanedaStoikov {
    static double shift_per_unit(double gamma, double sigma, double time_left) noexcept {
        return gamma * sigma * sigma * time_left;
    }
    static double width(double gamma, double sigma, double time_left, double k) noexcept {
        return shift_per_unit(gamma, sigma, time_left) + 2 / gamma * portable::log1p(gamma / k);
    }
};

// Learns sigma and k from today's past only.
//   sigma  the size of price moves: the squared change of the mid price per second,
//          averaged with a memory of ten minutes.
//   k      each market order reaches some distance from the mid price. If fills get
//          rarer like exp(-k * distance), the best guess for k is 1 / average distance.
class MarketEstimator {
public:
    static constexpr std::uint64_t kMinSeconds = 60, kMinOrders = 20;

    void on_event(const Event& e, const View& v) {
        if (v.trade_price != 0 && mid_ > 0) {
            // Trades of one market order share a time stamp. Only the furthest counts.
            if (e.ts != order_ts_) {
                if (reach_ > 0) distance_.add(reach_);
                order_ts_ = e.ts;
                order_mid_ = mid_;
                reach_ = 0;
            }
            reach_ = std::max(reach_, std::abs(v.trade_price / 10'000.0 - order_mid_));
        }
        const std::uint64_t second = e.ts / kNanos;
        if (second != second_ && mid_ > 0) {  // mid_ still is the price at the end of the last one
            const std::uint64_t gap = second - second_;
            if (sampled_ > 0 && gap <= 60)
                variance_.add((mid_ - sampled_) * (mid_ - sampled_) / static_cast<double>(gap));
            sampled_ = mid_;
        }
        second_ = second;
        const bool normal = v.trading && v.bbo.two_sided() && v.bbo.bid < v.bbo.ask;
        mid_ = normal ? (static_cast<double>(v.bbo.bid) + v.bbo.ask) / 20'000 : 0;
        if (!normal) sampled_ = 0;
    }

    bool ready() const noexcept {
        return variance_.count >= kMinSeconds && distance_.count >= kMinOrders && k() > 0;
    }
    double sigma() const noexcept { return std::sqrt(variance_.value()); }  // dollars, one second
    double k() const noexcept {                                             // per dollar
        return distance_.value() > 0 ? 1 / distance_.value() : 0;
    }

private:
    struct Average {  // remembers about 600 values; the first ones all count the same
        double sum = 0, weight = 0;
        std::uint64_t count = 0;
        void add(double x) noexcept {
            constexpr double keep = 1 - 1.0 / 600;
            sum = sum * keep + x;
            weight = weight * keep + 1;
            ++count;
        }
        double value() const noexcept { return weight > 0 ? sum / weight : 0; }
    };
    Average variance_, distance_;
    std::uint64_t second_ = 0, order_ts_ = 0;
    double mid_ = 0, sampled_ = 0, order_mid_ = 0, reach_ = 0;
};

struct AvellanedaStoikovParams {
    Qty quote_qty = 100;
    std::int64_t max_position = 1'000;
    double gamma = 0.01;    // dislike of risk, for an inventory counted in lots of 100 shares
    double sigma = 0;       // dollars per square root of a second; 0 = learn it
    double k = 0;           // per dollar; 0 = learn it
    std::uint64_t end = 0;  // when the position must be gone, ns since midnight
};

class AvellanedaStoikovMaker {
public:
    explicit AvellanedaStoikovMaker(const AvellanedaStoikovParams& p) : params_(p) {}

    void on_event(const Event& e, const View& v) { market_.on_event(e, v); }

    // The formulas have the shape of make_quotes: a width, and a shift per lot held.
    // Equal sizes on both sides turn its fair price into the mid price of the paper.
    le::Quotes quotes(const View& v) const {
        if ((params_.sigma <= 0 || params_.k <= 0) && !market_.ready()) return {};
        const double sigma = params_.sigma > 0 ? params_.sigma : market_.sigma();
        const double k = params_.k > 0 ? params_.k : market_.k();
        const double left = v.ts < params_.end ? static_cast<double>(params_.end - v.ts) / 1e9 : 0;
        const auto in_price_units = [](double dollars) {
            return static_cast<Price>(std::lround(std::min(dollars, 1'000.0) * 10'000));
        };
        le::MakerParams p;
        p.quote_qty = params_.quote_qty;
        p.max_position = params_.max_position;
        p.half_spread = in_price_units(AvellanedaStoikov::width(params_.gamma, sigma, left, k) / 2);
        p.skew_per_100 =
            in_price_units(AvellanedaStoikov::shift_per_unit(params_.gamma, sigma, left));
        const le::Bbo middle{v.bbo.bid, v.bbo.ask, v.bbo.bid_qty ? 1U : 0U,
                             v.bbo.ask_qty ? 1U : 0U};
        return le::make_quotes(middle, v.position, p);
    }
    const MarketEstimator& market() const noexcept { return market_; }

private:
    AvellanedaStoikovParams params_;
    MarketEstimator market_;
};

}  // namespace qb::backtest
