// The market that the strategies face: the price path and every incoming market order of one session.
// Nothing here depends on the strategy, so each strategy meets exactly the same luck
// (common random numbers), which makes comparisons between strategies far more precise.
#pragma once
#include "hawkes.hpp"
#include "random.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

struct World {
    // The textbook world of Avellaneda and Stoikov (2008), with the numbers from their paper.
    double start_price = 100;
    double sigma = 2;                                     // price volatility per session (a session lasts 1)
    double arrivals = 140;                                // A: market orders per session on each side
    double k = 1.5;                                       // an order reaches a quote at distance d with chance exp(-k d)
    double length = 1;

    // The assumptions that can be switched off. Zero means "as in the textbook".
    double self = 0, cross = 0;                           // clustering: orders triggered on the same / other side
    double beta_over_rate = 30;                           // how fast clusters fade, relative to the order rate
    double flow_r2 = 0;                                   // share of price variance caused by the order flow
    double informed = 0;                                  // share of orders from traders who know the future price
    double horizon = 0.1;                                 // how far ahead they see, as a part of the session

    double warm_up = 1;                                   // the market runs this long before trading, so strategies can learn

    // Permanent price move per order. The orders' share of the variance is flow_r2, and the random part of the
    // price supplies the rest, so total volatility stays sigma: impact adds adverse selection, not extra noise.
    double impact() const { return sigma * std::sqrt(flow_r2 / (2 * arrivals)) * (1 - (self - cross)); }
    double diffusion() const { return sigma * std::sqrt(1 - flow_r2); }
};

struct Arrival {
    double t;
    int side;                                             // +1: a buyer, who can hit our ask. -1: a seller.
    double reach;                                         // it trades with quotes up to this far from the mid
    double mid_before, mid_after;                         // mid-price just before and just after this order
    bool informed;
};
struct Session {
    std::vector<Arrival> arrivals;                        // times below 0 are the warm-up
    double end_price;
};

inline Session make_session(const World& w, std::uint64_t seed) {
    Random rng(seed);
    const double rate = 2 * w.arrivals;
    const Hawkes flow{rate * (1 - w.self - w.cross), w.self, w.cross, w.beta_over_rate * rate};
    Session s;
    double mid = 0, t = -w.warm_up, mid_at_open = 0;
    bool open = false;
    const auto drift_to = [&](double next) {              // Brownian motion between orders
        mid += w.diffusion() * std::sqrt(next - t) * rng.normal();
        t = next;
    };
    for (const Tick& x : simulate(flow, -w.warm_up, w.length, rng)) {
        if (!open && x.t >= 0) { drift_to(0); mid_at_open = mid; open = true; }
        drift_to(x.t);
        const bool informed = rng.uniform() < w.informed;
        const double before = mid, reach = rng.exponential(w.k);
        if (!informed) mid += w.impact() * x.side;
        s.arrivals.push_back({x.t, x.side, reach, before, mid, informed});
    }
    if (!open) { drift_to(0); mid_at_open = mid; }
    drift_to(w.length);
    const double shift = w.start_price - mid_at_open;     // so that every session opens at start_price
    for (Arrival& a : s.arrivals) { a.mid_before += shift; a.mid_after += shift; }
    s.end_price = mid + shift;

    // Informed traders look `horizon` ahead (to the next order after that time). They buy if the price will be
    // higher, and pay anything up to that future price, so they only take quotes that will lose us money.
    std::size_t j = 0;
    for (Arrival& a : s.arrivals) {
        while (j < s.arrivals.size() && s.arrivals[j].t < a.t + w.horizon) ++j;
        if (!a.informed) continue;
        const double move = (j < s.arrivals.size() ? s.arrivals[j].mid_before : s.end_price) - a.mid_before;
        a.side = move > 0 ? 1 : -1;
        a.reach = std::abs(move);
    }
    return s;
}
