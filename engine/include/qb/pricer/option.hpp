#pragma once
// What an option is, and what a price is.
#include <cmath>
#include <stdexcept>
#include <string>

namespace qb {

enum class OptionType { Put, Call };
enum class ExerciseStyle { European, American };

struct OptionSpec {
    OptionType type = OptionType::Put;
    ExerciseStyle style = ExerciseStyle::European;
    double spot = 100;    // stock price now
    double strike = 100;  // fixed price in the contract
    double rate = 0;      // interest a year: 0.05 is 5%
    double dividend = 0;  // dividend a year, paid all the time
    double vol = 0.2;     // volatility a year: 0.2 is 20%
    double years = 1;     // time to the end date

    // +1 for a call, -1 for a put. Many formulas differ only in this sign.
    double sign() const noexcept { return type == OptionType::Call ? 1.0 : -1.0; }
    bool american() const noexcept { return style == ExerciseStyle::American; }
    // What the holder gets by using the option at this stock price.
    double payoff(double stock) const noexcept { return std::fmax(sign() * (stock - strike), 0.0); }
};

// Change in price for a change of 1 in one input. Vega is per 1.00 of volatility
// (so 1% is vega / 100). Theta is per year of passing time (a day is theta / 365).
// A Greek that a method cannot give is NaN.
struct Greeks {
    double delta = 0, gamma = 0, vega = 0, theta = 0;
};

// A bad input. `code` is short and stable, for programs. what() is for people.
struct PricerError : std::invalid_argument {
    PricerError(std::string c, const std::string& message)
        : std::invalid_argument(message), code(std::move(c)) {}
    std::string code;
};

inline constexpr double kMinVol = 1e-3, kMaxVol = 3;

// Checks everything once, at the edge. The code behind may trust its input.
inline void validate(const OptionSpec& o) {
    const auto check = [](bool ok, const char* code, const char* message) {
        if (!ok) throw PricerError(code, message);  // a NaN fails every comparison
    };
    check(o.spot >= 1e-4 && o.spot <= 1e7, "bad_spot",
          "spot must be between 0.0001 and 10,000,000");
    check(o.strike >= 1e-4 && o.strike <= 1e7, "bad_strike",
          "strike must be between 0.0001 and 10,000,000");
    check(o.spot / o.strike >= 0.01 && o.spot / o.strike <= 100, "bad_strike",
          "spot and strike must be within a factor of 100 of each other");
    check(o.years >= 1e-4 && o.years <= 10, "bad_years", "years must be between 0.0001 and 10");
    check(o.vol >= kMinVol && o.vol <= kMaxVol, "bad_vol", "vol must be between 0.001 and 3");
    // Below zero, early use can make sense in two separate price ranges at once.
    // The grid's direct solver assumes one range, so such inputs are refused.
    check(o.rate >= 0 && o.rate <= 0.5, "bad_rate", "rate must be between 0 and 0.5");
    check(o.dividend >= 0 && o.dividend <= 0.5, "bad_dividend",
          "dividend must be between 0 and 0.5");
}

}  // namespace qb
