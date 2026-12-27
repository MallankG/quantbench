#pragma once
// Reverse-mode automatic differentiation: run a calculation once while writing
// each step on a tape, then walk the tape backwards. One walk gives the slope of
// the result with respect to EVERY input. Nudging inputs one by one needs at
// least one extra calculation for each.
//
// Each step on the tape has at most two inputs. It stores where they are and how
// fast the step's result changes with each. Walking back applies the chain rule:
//   slope of input += slope of result * local slope
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace qb {

class Tape;

// A number that remembers where it stands on the tape. One made from a plain
// double is a constant: it has no tape and no slope.
struct Var {
    Var(double v) : value(v) {}  // NOLINT: implicit on purpose, so that 2 * x works
    Var(double v, Tape* t, std::uint32_t i) : value(v), tape(t), at(i) {}
    double value;
    Tape* tape = nullptr;
    std::uint32_t at = 0;
};

class Tape {
public:
    Tape() {
        steps_.reserve(64);    // enough for a formula without growing
        steps_.push_back({});  // place 0 is a bin for the slopes of constants
    }

    Var input(double v) { return {v, this, push(0, 0, 0, 0)}; }

    // How long the tape is now. Give it to sweep() to rewind to this point.
    std::size_t mark() const noexcept { return steps_.size(); }

    // Walks back from the end to `from` and drops those steps. Slopes that belong
    // to earlier steps stay and add up. A simulation puts the shared start on the
    // tape once, then records, sweeps and drops one path at a time, so memory does
    // not grow with the number of paths.
    void sweep(const Var& result, std::size_t from) {
        if (result.tape == nullptr) return;  // a constant: nothing to add
        steps_[result.at].slope += 1;
        sweep(from);
    }
    void sweep(std::size_t from) {
        for (std::size_t i = steps_.size(); i-- > from;) {
            const Step& s = steps_[i];
            steps_[s.a].slope += s.slope * s.da;
            steps_[s.b].slope += s.slope * s.db;
        }
        steps_.resize(from);
    }
    double slope(const Var& x) const { return steps_[x.at].slope; }

    std::uint32_t push(std::uint32_t a, double da, std::uint32_t b, double db) {
        steps_.push_back({a, b, da, db, 0});
        return static_cast<std::uint32_t>(steps_.size() - 1);
    }

private:
    struct Step {
        std::uint32_t a = 0, b = 0;
        double da = 0, db = 0;
        double slope = 0;
    };
    std::vector<Step> steps_;
};

namespace detail {
inline Var record(double v, const Var& x, double dx) {
    return x.tape ? Var{v, x.tape, x.tape->push(x.at, dx, 0, 0)} : Var{v};
}
inline Var record(double v, const Var& x, double dx, const Var& y, double dy) {
    if (!y.tape) return record(v, x, dx);
    if (!x.tape) return record(v, y, dy);
    return {v, x.tape, x.tape->push(x.at, dx, y.at, dy)};
}
}  // namespace detail

inline Var operator+(const Var& x, const Var& y) {
    return detail::record(x.value + y.value, x, 1, y, 1);
}
inline Var operator-(const Var& x, const Var& y) {
    return detail::record(x.value - y.value, x, 1, y, -1);
}
inline Var operator-(const Var& x) { return detail::record(-x.value, x, -1); }
inline Var operator*(const Var& x, const Var& y) {
    return detail::record(x.value * y.value, x, y.value, y, x.value);
}
inline Var operator/(const Var& x, const Var& y) {
    const double q = x.value / y.value;
    return detail::record(q, x, 1 / y.value, y, -q / y.value);
}
inline Var exp(const Var& x) {
    const double e = std::exp(x.value);
    return detail::record(e, x, e);
}
inline Var log(const Var& x) { return detail::record(std::log(x.value), x, 1 / x.value); }
inline Var sqrt(const Var& x) {
    const double r = std::sqrt(x.value);
    return detail::record(r, x, 0.5 / r);
}
inline Var erfc(const Var& x) {
    return detail::record(std::erfc(x.value), x,
                          -2 * std::numbers::inv_sqrtpi * std::exp(-x.value * x.value));
}
inline Var positive_part(const Var& x) { return x.value > 0 ? x : Var{0.0}; }
inline double positive_part(double x) { return x > 0 ? x : 0; }

}  // namespace qb
