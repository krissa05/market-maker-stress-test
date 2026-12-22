// The few statistics that the project needs.
#pragma once
#include "random.hpp"
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

inline double mean(std::span<const double> x) {
    double s = 0;
    for (double v : x) s += v;
    return s / (double)x.size();
}
inline double stdev(std::span<const double> x) {
    const double m = mean(x);
    double s = 0;
    for (double v : x) s += (v - m) * (v - m);
    return std::sqrt(s / (double)(x.size() - 1));
}
inline double std_error(std::span<const double> x) { return stdev(x) / std::sqrt((double)x.size()); }
inline double quantile(std::vector<double> x, double q) {
    const auto k = x.begin() + (std::ptrdiff_t)(q * (double)(x.size() - 1));
    std::nth_element(x.begin(), k, x.end());
    return *k;
}

// Kolmogorov-Smirnov: the largest gap between the data and the Exponential(1) distribution, and the chance
// of a gap at least this large if the data really were Exponential(1).
struct KsTest { double distance, p_value; };
inline KsTest ks_exponential(std::vector<double> x) {
    std::sort(x.begin(), x.end());
    const double n = (double)x.size();
    double d = 0;
    for (std::size_t i = 0; i < x.size(); ++i) {
        const double cdf = 1 - std::exp(-x[i]);
        d = std::max({d, cdf - (double)i / n, (double)(i + 1) / n - cdf});
    }
    const double z = (std::sqrt(n) + 0.12 + 0.11 / std::sqrt(n)) * d;
    if (z < 0.2) return {d, 1.0};
    double p = 0;
    for (int k = 1; k <= 100; ++k) p += (k % 2 ? 2 : -2) * std::exp(-2.0 * k * k * z * z);
    return {d, std::clamp(p, 0.0, 1.0)};
}

struct Interval { double value, low, high; };
// 95% interval for a mean, using the normal approximation.
inline Interval mean_interval(std::span<const double> x) {
    const double m = mean(x), half = 1.96 * std_error(x);
    return {m, m - half, m + half};
}
// 95% bootstrap interval for stdev(a) / stdev(b), resampling the same sessions from both.
inline Interval stdev_ratio_interval(std::span<const double> a, std::span<const double> b, int rounds = 1000) {
    Random rng(99);
    std::vector<double> ratios, x(a.size()), y(a.size());
    for (int r = 0; r < rounds; ++r) {
        for (std::size_t i = 0; i < a.size(); ++i) {
            const auto k = (std::size_t)(rng.uniform() * (double)a.size());
            x[i] = a[k]; y[i] = b[k];
        }
        ratios.push_back(stdev(x) / stdev(y));
    }
    return {stdev(a) / stdev(b), quantile(ratios, 0.025), quantile(ratios, 0.975)};
}
