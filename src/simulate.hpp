// Runs a strategy through sessions of the formula's own world, where a quote at distance d trades when an
// order's reach is at least d. There is no order book here; exchange.hpp repeats this on the real engine.
#pragma once
#include "stats.hpp"
#include "strategy.hpp"
#include "world.hpp"
#include <array>
#include <functional>
#include <thread>
#include <vector>

constexpr std::array<double, 5> kMarkoutDelays{0.005, 0.02, 0.05, 0.1, 0.2};

struct Trade { double t; int side; double price, mid; };  // side: +1 we bought, -1 we sold

struct SessionResult {
    double profit = 0;                                    // cash plus inventory at the final price
    double spread_earned = 0;                             // distance from the mid when we traded; the rest is inventory loss
    double final_inventory = 0, max_inventory = 0;
    double trades = 0;
    std::array<double, kMarkoutDelays.size()> markout{};  // summed over trades
};

// The mid-price at time t: the last value seen up to then.
class PriceLookup {
public:
    explicit PriceLookup(const Session& s) : s_(s) {}
    double at(double t, double session_length) {          // t must not go backwards between calls
        if (t >= session_length) return s_.end_price;
        while (next_ < s_.arrivals.size() && s_.arrivals[next_].t <= t) ++next_;
        return next_ ? s_.arrivals[next_ - 1].mid_after : s_.arrivals[0].mid_before;
    }
private:
    const Session& s_;
    std::size_t next_ = 0;
};

// Turns a list of trades into profit, risk and markouts.
inline SessionResult score(const std::vector<Trade>& trades, const Session& s, const World& w) {
    SessionResult r;
    double cash = 0, inventory = 0;
    for (const Trade& x : trades) {
        cash -= x.side * x.price;
        inventory += x.side;
        r.spread_earned += x.side * (x.mid - x.price);
        r.max_inventory = std::max(r.max_inventory, std::abs(inventory));
    }
    r.profit = cash + inventory * s.end_price;
    r.final_inventory = inventory;
    r.trades = (double)trades.size();
    for (std::size_t h = 0; h < kMarkoutDelays.size(); ++h) {
        PriceLookup price(s);
        for (const Trade& x : trades) r.markout[h] += x.side * (price.at(x.t + kMarkoutDelays[h], w.length) - x.price);
    }
    return r;
}

inline SessionResult run_formula_world(const Session& s, const World& w, const Settings& settings) {
    Strategy strategy(settings, w);
    std::vector<Trade> trades;
    double inventory = 0;
    for (const Arrival& a : s.arrivals) {
        if (a.t >= 0) {
            const Quote q = strategy.quote(a.t, inventory);
            const double distance = a.side > 0 ? q.ask_distance : q.bid_distance;
            if (distance <= a.reach) {
                trades.push_back({a.t, -a.side, a.mid_before + a.side * distance, a.mid_before});
                inventory -= a.side;
            }
        }
        strategy.on_market_order(a.t, a.side, a.mid_before);
    }
    return score(trades, s, w);
}

// All sessions of one strategy in one world.
struct Results {
    std::vector<double> profit, spread_earned, final_inventory, max_inventory, trades;
    std::array<double, kMarkoutDelays.size()> markout{};  // average per trade

    double loss_probability() const {
        return (double)std::count_if(profit.begin(), profit.end(), [](double p) { return p < 0; }) / (double)profit.size();
    }
    // Risk-adjusted profit: mean - gamma / 2 * variance, the trade-off that the formula itself optimises
    // (approximately). One value per session, so that it gets a standard error like any other mean.
    std::vector<double> risk_adjusted(double gamma = 0.1) const {
        const double m = mean(profit);
        std::vector<double> out;
        for (double p : profit) out.push_back(p - gamma / 2 * (p - m) * (p - m));
        return out;
    }
};

using Runner = std::function<SessionResult(const Session&, const World&, const Settings&)>;

// Runs sessions first_seed, first_seed + 1, ... on all processor cores.
inline Results run(const World& w, const Settings& settings, int sessions, std::uint64_t first_seed, const Runner& runner = run_formula_world) {
    std::vector<SessionResult> each((std::size_t)sessions);
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::jthread> threads;
    for (unsigned c = 0; c < cores; ++c)
        threads.emplace_back([&, c] {
            for (std::size_t i = c; i < each.size(); i += cores) each[i] = runner(make_session(w, first_seed + i), w, settings);
        });
    threads.clear();                                      // waits for all of them
    Results r;
    double trades = 0;
    for (const SessionResult& s : each) {
        r.profit.push_back(s.profit); r.spread_earned.push_back(s.spread_earned); r.trades.push_back(s.trades);
        r.final_inventory.push_back(s.final_inventory); r.max_inventory.push_back(s.max_inventory);
        trades += s.trades;
        for (std::size_t h = 0; h < kMarkoutDelays.size(); ++h) r.markout[h] += s.markout[h];
    }
    for (double& m : r.markout) m /= std::max(1.0, trades);
    return r;
}
