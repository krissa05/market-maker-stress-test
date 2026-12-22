// Hawkes process for buy and sell orders: every order makes more orders likely for a while.
//
//   rate of buys at time t  =  mu/2 + self * beta * (recent buys) + cross * beta * (recent sells)
//   recent buys             =  sum of exp(-beta * (t - t_i)) over past buys;    sells mirror this
//
// Adding both sides gives the ordinary one-dimensional process, rate = mu + n * beta * (recent orders).
// n = self + cross is the branching ratio: the average number of orders that each order triggers.
#pragma once
#include "optimize.hpp"
#include "random.hpp"
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

struct Hawkes {
    double mu = 1;                                        // background rate, both sides together
    double self = 0, cross = 0;                           // orders triggered on the same and the other side
    double beta = 1;                                      // how fast the excitement fades
    double branching() const { return self + cross; }
    double mean_rate() const { return mu / (1 - branching()); }
};
struct Tick { double t; int side; };                      // side: +1 buyer started the trade, -1 seller did

// Ogata's thinning. Between events the rate only falls, so the rate now is an upper bound: draw the next
// candidate from the bound and keep it with probability (true rate) / (bound).
inline std::vector<Tick> simulate(const Hawkes& h, double from, double to, Random& rng) {
    std::vector<Tick> out;
    double t = from, buys = 0, sells = 0;
    const double jump = h.branching() * h.beta;
    while (true) {
        const double bound = h.mu + jump * (buys + sells);
        const double wait = rng.exponential(bound);
        t += wait;
        if (t > to) return out;
        const double decay = std::exp(-h.beta * wait);
        buys *= decay; sells *= decay;
        const double rate = h.mu + jump * (buys + sells);
        if (rng.uniform() * bound > rate) continue;
        const double buy_rate = h.mu / 2 + h.beta * (h.self * buys + h.cross * sells);
        const bool buy = rng.uniform() * rate < buy_rate;
        out.push_back({t, buy ? 1 : -1});
        (buy ? buys : sells) += 1;
    }
}

// Calls visit(rate just before event i, expected number of events since event i - 1) for each event.
// The running sum `recent` turns an O(n^2) double sum into one O(n) pass.
template <class Visit>
void walk(const Hawkes& h, std::span<const Tick> ticks, double start, Visit visit) {
    double recent = 0, previous = start;
    const double n = h.branching();
    for (std::size_t i = 0; i < ticks.size(); ++i) {
        const double gap = ticks[i].t - previous, decay = std::exp(-h.beta * gap);
        const double expected = h.mu * gap + n * recent * (1 - decay);
        recent *= decay;
        visit(i, h.mu + n * h.beta * recent, expected);
        recent += 1;
        previous = ticks[i].t;
    }
}
// Log-likelihood of events number `first` onwards, given all the earlier ones as history. It stops at the
// last event, so a fit and a held-out score are computed in the same way.
inline double log_likelihood(const Hawkes& h, std::span<const Tick> ticks, double start, std::size_t first = 0) {
    double sum = 0;
    walk(h, ticks, start, [&](std::size_t i, double rate, double expected) {
        if (i >= first) sum += std::log(rate) - expected;
    });
    return sum;
}
// If the model is right, these are independent Exponential(1) variables.
inline std::vector<double> residuals(const Hawkes& h, std::span<const Tick> ticks, double start, std::size_t first = 0) {
    std::vector<double> out;
    walk(h, ticks, start, [&](std::size_t i, double, double expected) { if (i >= first) out.push_back(expected); });
    return out;
}
// Log-likelihood of which side each order was on, given when the orders came.
inline double side_log_likelihood(const Hawkes& h, std::span<const Tick> ticks) {
    double buys = 0, sells = 0, sum = 0, previous = ticks.empty() ? 0 : ticks[0].t;
    for (const Tick& x : ticks) {
        const double decay = std::exp(-h.beta * (x.t - previous));
        buys *= decay; sells *= decay; previous = x.t;
        const double same = x.side > 0 ? buys : sells, other = x.side > 0 ? sells : buys;
        const double rate = h.mu / 2 + h.beta * (h.self * same + h.cross * other);
        sum += std::log(rate / (h.mu + h.branching() * h.beta * (buys + sells)));
        (x.side > 0 ? buys : sells) += 1;
    }
    return sum;
}

// Maximum likelihood in two steps: first the times (mu, branching, beta), then the split of the
// branching ratio between same-side and other-side orders. The log and logistic transforms keep
// mu and beta positive and the ratios between 0 and 1.
inline Hawkes fit(std::span<const Tick> ticks, double start) {
    const auto logistic = [](double x) { return 1 / (1 + std::exp(-x)); };
    const double rate = (double)ticks.size() / (ticks.back().t - start);
    Hawkes best;
    double best_score = -INFINITY;
    for (double speed : {2.0, 30.0}) {                    // two starting points, in case one gets stuck
        const auto unpack = [&](const Point& p) { return Hawkes{std::exp(p[0]), logistic(p[1]), 0, std::exp(p[2])}; };
        const Point p = minimise([&](const Point& q) { return -log_likelihood(unpack(q), ticks, start); },
                                 {std::log(rate / 2), 0.0, std::log(rate * speed)});
        const double score = log_likelihood(unpack(p), ticks, start);
        if (score > best_score) { best_score = score; best = unpack(p); }
    }
    const double n = best.self;
    const auto split = [&](double x) { Hawkes h = best; h.self = n * logistic(x); h.cross = n - h.self; return h; };
    return split(minimise([&](const Point& q) { return -side_log_likelihood(split(q[0]), ticks); }, {0.5})[0]);
}
