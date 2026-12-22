// Nelder-Mead minimiser: finds a minimum of f using function values only, no derivatives.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

using Point = std::vector<double>;

template <class F>
Point minimise(F f, const Point& start, double step = 0.5, double tolerance = 1e-7, int max_iterations = 4000) {
    struct Vertex { Point x; double y; };
    const std::size_t n = start.size();
    std::vector<Vertex> s{{start, f(start)}};             // the simplex: n + 1 trial points
    for (std::size_t i = 0; i < n; ++i) { Point x = start; x[i] += step; s.push_back({x, f(x)}); }

    for (int it = 0; it < max_iterations; ++it) {
        std::sort(s.begin(), s.end(), [](const Vertex& a, const Vertex& b) { return a.y < b.y; });
        double size = 0;
        for (std::size_t j = 0; j < n; ++j) size = std::max(size, std::abs(s[n].x[j] - s[0].x[j]));
        if (size < 1e-5 && s[n].y - s[0].y < tolerance) break;

        Point centre(n, 0.0);                             // of every point but the worst
        for (std::size_t i = 0; i < n; ++i) for (std::size_t j = 0; j < n; ++j) centre[j] += s[i].x[j] / (double)n;
        const auto along = [&](double t) {                // t = 1 is the worst point, t = -1 its reflection
            Point x(n);
            for (std::size_t j = 0; j < n; ++j) x[j] = centre[j] + t * (s[n].x[j] - centre[j]);
            return Vertex{x, f(x)};
        };
        const Vertex reflected = along(-1);
        if (reflected.y < s[0].y) {
            const Vertex expanded = along(-2);
            s[n] = expanded.y < reflected.y ? expanded : reflected;
        } else if (reflected.y < s[n - 1].y) {
            s[n] = reflected;
        } else {
            const Vertex contracted = reflected.y < s[n].y ? along(-0.5) : along(0.5);
            if (contracted.y < std::min(reflected.y, s[n].y)) s[n] = contracted;
            else for (std::size_t i = 1; i <= n; ++i) {   // nothing helped: shrink towards the best point
                for (std::size_t j = 0; j < n; ++j) s[i].x[j] = (s[i].x[j] + s[0].x[j]) / 2;
                s[i].y = f(s[i].x);
            }
        }
    }
    return std::min_element(s.begin(), s.end(), [](const Vertex& a, const Vertex& b) { return a.y < b.y; })->x;
}
