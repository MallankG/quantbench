#pragma once
// The paper's formula for the value of a place in the queue (Moallemi and Yuan, 2016
// draft, sections 2 and 3). All prices are in ticks, all rates per minute.
//
// Seen from one resting sell order with q shares in front of it, three things happen:
//   trades   `trades` per minute, half of them buys. A buy of at least q shares fills
//            us; a smaller one moves us up. Every trade also moves the fair price a bit.
//   cancels  `cancels` per minute. Each leaves a random part of the queue ahead of us.
//   jumps    `jumps` per minute. With probability p_away the price jumps up through us
//            and fills us, else somebody offers a better price and we cancel.
//
// The answer has the form  value = alpha(q) * premium - beta(q), where
//   alpha          is the chance to be filled,
//   premium        is what a fill earns right away: half the spread plus the rebate,
//   beta / alpha   is the adverse selection: how far the price has moved against us.
// alpha and beta solve two linear equations in which the value at q depends only on
// smaller queues. So we walk up a grid from q = 0.
#include <functional>

#include "qb/backtest/queue_study.hpp"
#include "qb/backtest/stats.hpp"

namespace qb::backtest {

struct SizeLaw {                                 // the size of one market order, in shares
    std::function<double(double)> below;         // chance that it is at most x
    std::function<double(double)> shares_below;  // average of size, counting only sizes up to x
    double mean = 0;

    static SizeLaw lognormal(double mu, double sd) {
        const auto normal = [](double z) { return 0.5 * std::erfc(-z / std::sqrt(2.0)); };
        const double mean = std::exp(mu + sd * sd / 2);
        return {[=](double x) { return x <= 0 ? 0 : normal((std::log(x) - mu) / sd); },
                [=](double x) { return x <= 0 ? 0 : mean * normal((std::log(x) - mu) / sd - sd); },
                mean};
    }
};

struct QueueModelInputs {
    double trades = 0, cancels = 0, jumps = 0;
    double p_away = 0.5;
    double jump_away = 0;  // average move after a jump away, ticks
    double impact = 0;     // ticks per share traded
    SizeLaw size;
    std::vector<double> kept;  // what a cancel leaves of the queue: equally likely values, 0 to 1
};

class QueueModel {
public:
    QueueModel(const QueueModelInputs& in, double longest_queue, std::size_t steps = 2'000)
        : h_(longest_queue / static_cast<double>(steps)), alpha_(steps + 1), beta_(steps + 1) {
        const double half = in.trades / 2, all = half + in.jumps + in.cancels;
        const double up = in.p_away * in.jump_away;  // average of max(jump, 0)
        const double away = half + in.jumps;         // what can end us at the front
        alpha_[0] = (half + in.jumps * in.p_away) / away;
        beta_[0] = (in.jumps * up + half * in.impact * in.size.mean * (1 - alpha_[0])) / away;

        // Chance and average size of a buy within each grid cell. `near` is the weight of
        // the cell's left end when a value inside is read off a straight line.
        std::vector<double> chance(steps + 1), near(steps + 1), shares(steps + 1);
        for (std::size_t j = 1; j <= steps; ++j) {
            const double left = static_cast<double>(j - 1) * h_, right = left + h_;
            chance[j] = in.size.below(right) - in.size.below(left);
            shares[j] = in.size.shares_below(right) - in.size.shares_below(left);
            near[j] = chance[j] - (shares[j] - left * chance[j]) / h_;
        }
        const double each = in.kept.empty() ? 0 : in.cancels / static_cast<double>(in.kept.size());
        for (std::size_t i = 1; i <= steps; ++i) {
            const double q = static_cast<double>(i) * h_;
            // Everything that is already known goes into a and b; `self` collects how
            // much the value at q depends on itself (tiny trades, tiny cancels).
            double a = half * (1 - in.size.below(q)) + in.jumps * in.p_away;
            double b = in.jumps * up, self = 0, moved = 0;
            for (std::size_t j = 1; j <= i; ++j) {
                const double far = chance[j] - near[j];
                const std::size_t to = i - j;
                if (j == 1) self += half * near[j];
                else a += half * near[j] * alpha_[to + 1], b += half * near[j] * beta_[to + 1];
                a += half * far * alpha_[to];
                b += half * far * beta_[to];
                moved += shares[j] * alpha_[to];
            }
            for (const double part : in.kept) {
                const double at = part * static_cast<double>(i);
                const auto k = std::min(static_cast<std::size_t>(at), i - 1);
                const double w = at - static_cast<double>(k);
                a += each * (1 - w) * alpha_[k];
                b += each * (1 - w) * beta_[k];
                if (k + 1 == i) self += each * w;
                else a += each * w * alpha_[k + 1], b += each * w * beta_[k + 1];
            }
            alpha_[i] = a / (all - self);
            // Trades push the fair price: buys (up) that fill us or move us up, sells (down).
            const double impact = in.impact * (moved + (in.size.mean - in.size.shares_below(q)) -
                                               in.size.mean * alpha_[i]);
            beta_[i] = (b + half * impact) / (all - self);
        }
    }

    double fill_chance(double q) const { return read(alpha_, q); }
    double value(double q, double premium) const {
        return read(alpha_, q) * premium - read(beta_, q);
    }
    double adverse_selection(double q) const { return read(beta_, q) / read(alpha_, q); }

private:
    double read(const std::vector<double>& v, double q) const {
        const double at = std::clamp(q / h_, 0.0, static_cast<double>(v.size() - 1));
        const auto k = std::min(static_cast<std::size_t>(at), v.size() - 2);
        const double w = at - static_cast<double>(k);
        return v[k] * (1 - w) + v[k + 1] * w;
    }
    double h_;
    std::vector<double> alpha_, beta_;
};

// Turns one day's measurements into the inputs of the formula, the way the paper does.
inline QueueModelInputs model_inputs(const QueueInputs& day, double tick_dollars = 0.01) {
    QueueModelInputs in;
    if (day.minutes <= 0 || day.trade_sizes.size() < 2 || day.jumps_away.empty()) return in;
    Moments log_size, away, minute;
    double total = 0;
    for (const double s : day.trade_sizes) log_size.add(std::log(s)), total += s;
    for (const double j : day.jumps_away) away.add(j);
    for (const double m : day.minute_moves) minute.add(m);
    in.size = SizeLaw::lognormal(log_size.mean, log_size.sd());
    in.trades = static_cast<double>(day.trade_sizes.size()) / day.minutes;
    // Cancels and jumps were counted on both sides. One order cares about one side.
    in.cancels = static_cast<double>(day.cancel_fractions.size()) / 2 / day.minutes;
    const auto jumps = static_cast<double>(day.jumps_away.size() + day.jumps_towards.size());
    in.jumps = jumps / 2 / day.minutes;
    in.p_away = static_cast<double>(day.jumps_away.size()) / jumps;
    in.jump_away = away.mean;
    // The paper's rule of thumb: impact = 0.0156 * (price * daily volatility)^(4/3) *
    // (daily volume)^(-2/3), in dollars per share. A trading day has 390 minutes.
    const double daily_move = minute.sd() * std::sqrt(390.0);
    const double volume = day.shares * 390 / day.minutes;
    if (volume > 0)
        in.impact =
            0.0156 * std::pow(daily_move, 4.0 / 3) * std::pow(volume, -2.0 / 3) / tick_dollars;
    // 200 values that stand for the whole distribution.
    std::vector<double> gone = day.cancel_fractions;
    std::sort(gone.begin(), gone.end());
    for (std::size_t i = 0; i < 200 && !gone.empty(); ++i)
        in.kept.push_back(1 - gone[(2 * i + 1) * gone.size() / 400]);
    return in;
}

}  // namespace qb::backtest
