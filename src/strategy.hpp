// The market-making strategies. Each one turns what it can see into a bid and an ask.
#pragma once
#include "world.hpp"
#include <cmath>
#include <deque>
#include <limits>

constexpr double kNoQuote = std::numeric_limits<double>::infinity();   // a distance that nobody reaches

// Distances from the mid-price. A negative distance means quoting past the mid to get rid of inventory.
struct Quote { double bid_distance, ask_distance; };

struct Settings {
    double gamma = 0.1;                                   // risk aversion
    bool manage_inventory = true;                         // false gives the symmetric strategy
    // The improvements of step 6. Zero switches each one off.
    double widen = 0;                                     // 1. add this many times the estimated adverse move to each side
    double lean = 0;                                      // 2. shift both quotes towards recent buying or selling pressure
    double burst = 0;                                     // 3. stop quoting the side under attack above this pressure
    double max_inventory = 0;                             // 4. never hold more than this
    double markout_delay = 0.02;                          // how long after an order the adverse move is measured
    double memory = 0.02;                                 // how long pressure lasts
};

// Avellaneda-Stoikov (2008):
//   reservation price  r = s - q * gamma * sigma^2 * (T - t)
//   total spread         = gamma * sigma^2 * (T - t) + (2 / gamma) * ln(1 + gamma / k)
inline double as_shift(double inventory, double gamma, double sigma, double time_left) {
    return -inventory * gamma * sigma * sigma * time_left;
}
inline double as_spread(double gamma, double sigma, double k, double time_left) {
    return gamma * sigma * sigma * time_left + 2 / gamma * std::log(1 + gamma / k);
}

class Strategy {
public:
    Strategy(const Settings& s, const World& w) : s_(s), sigma_(w.sigma), k_(w.k), length_(w.length) {}

    // Called after every market order, ours or not: everyone can see trades. Nothing here is told the true
    // impact, clustering or informed share; they are only felt through the prices that follow each order.
    void on_market_order(double t, int side, double mid_before) {
        settle(t, mid_before);
        pressure_ = pressure_ * std::exp(-(t - last_) / s_.memory) + side;
        last_ = t;
        waiting_.push_back({t, side, mid_before});
    }
    Quote quote(double t, double inventory) const {
        const double left = length_ - t;
        const double half = as_spread(s_.gamma, sigma_, k_, left) / 2 + s_.widen * adverse_move();
        const double pressure = pressure_ * std::exp(-(t - last_) / s_.memory);
        double shift = s_.manage_inventory ? as_shift(inventory, s_.gamma, sigma_, left) : 0;
        shift += s_.lean * adverse_move() * pressure;
        Quote q{half - shift, half + shift};
        if (s_.burst > 0 && pressure > s_.burst) q.ask_distance = kNoQuote;       // buyers are attacking the ask
        if (s_.burst > 0 && pressure < -s_.burst) q.bid_distance = kNoQuote;
        if (s_.max_inventory > 0 && inventory >= s_.max_inventory) q.bid_distance = kNoQuote;
        if (s_.max_inventory > 0 && inventory <= -s_.max_inventory) q.ask_distance = kNoQuote;
        return q;
    }
    // Average move of the price in the direction of an order, markout_delay later. Never below zero.
    double adverse_move() const { return count_ ? std::max(0.0, sum_ / count_) : 0; }

private:
    struct Seen { double t; int side; double mid; };
    Settings s_;
    double sigma_, k_, length_;
    double pressure_ = 0, last_ = -1e9;                   // recent buys minus recent sells, fading over `memory`
    std::deque<Seen> waiting_;                            // orders whose later price is not known yet
    double sum_ = 0, count_ = 0;

    void settle(double t, double mid) {
        while (!waiting_.empty() && t - waiting_.front().t >= s_.markout_delay) {
            sum_ += waiting_.front().side * (mid - waiting_.front().mid);
            ++count_;
            waiting_.pop_front();
        }
    }
};
