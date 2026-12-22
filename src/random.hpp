// Random numbers that come out the same on every compiler. The standard fixes the output of
// std::mt19937_64, but not of std::normal_distribution and friends, so those are written out here.
#pragma once
#include <cmath>
#include <cstdint>
#include <random>

class Random {
public:
    explicit Random(std::uint64_t seed) : engine_(seed) {}
    double uniform() { return (double)(engine_() >> 11) * 0x1.0p-53; }                      // in [0, 1)
    double exponential(double rate) { return -std::log1p(-uniform()) / rate; }
    double normal() {                                                                        // Box-Muller
        const double r = std::sqrt(2 * exponential(1)), angle = 2 * 3.14159265358979323846 * uniform();
        return r * std::cos(angle);
    }
private:
    std::mt19937_64 engine_;
};
