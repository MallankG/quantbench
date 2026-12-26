#pragma once
// Random numbers that give the same paths for the same seed on every compiler.
// std::normal_distribution does not promise that.
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace qb {

// xoshiro256++ by Blackman and Vigna: fast, and passes the usual test suites.
class Random {
public:
    explicit Random(std::uint64_t seed) noexcept {
        for (auto& word : state_) {  // splitmix64 turns a small seed into 256 mixed bits
            seed += 0x9e3779b97f4a7c15U;
            std::uint64_t z = seed;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9U;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebU;
            word = z ^ (z >> 31);
        }
    }
    std::uint64_t bits() noexcept {
        auto& s = state_;
        const std::uint64_t out = std::rotl(s[0] + s[3], 23) + s[0], t = s[1] << 17;
        s[2] ^= s[0];
        s[3] ^= s[1];
        s[1] ^= s[2];
        s[0] ^= s[3];
        s[2] ^= t;
        s[3] = std::rotl(s[3], 45);
        return out;
    }
    // Between 0 and 1, never exactly either, so its logarithm is always finite.
    double uniform() noexcept { return (static_cast<double>(bits() >> 12) + 0.5) * 0x1p-52; }
    // Box-Muller: a random angle and a random distance give two normal draws.
    double normal() noexcept {
        if (have_spare_) {
            have_spare_ = false;
            return spare_;
        }
        const double distance = std::sqrt(-2 * std::log(uniform()));
        const double angle = 2 * std::numbers::pi * uniform();
        spare_ = distance * std::sin(angle);
        have_spare_ = true;
        return distance * std::cos(angle);
    }

private:
    std::uint64_t state_[4];
    double spare_ = 0;
    bool have_spare_ = false;
};

}  // namespace qb
