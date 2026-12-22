// What both replay programs share: reading a day of Binance trades, the strategies and settings that are
// tried, how a choice is scored, and the helpers for walking forward through many days.
#pragma once
#include "replay.hpp"
#include "stats.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

struct Day { std::string name; std::vector<RealOrder> orders; };

// Reads a .zip from Binance's archive (with unzip, or Python's zip reader where unzip is missing) or a plain .csv.
inline Day load(const std::string& path) {
    const bool zip = path.size() > 4 && path.substr(path.size() - 4) == ".zip";
    const std::string cmd = !zip ? "cat '" + path + "'"
        : std::system("command -v unzip > /dev/null 2>&1") == 0 ? "unzip -p '" + path + "'"
        : "python3 -c 'import sys, zipfile, shutil; z = zipfile.ZipFile(sys.argv[1]); "
          "shutil.copyfileobj(z.open(z.namelist()[0]), sys.stdout.buffer)' '" + path + "'";
    std::FILE* p = popen(cmd.c_str(), "r");
    if (!p) throw std::runtime_error("cannot run unzip on " + path);
    Day d{path.substr(path.find_last_of('/') + 1), read_real_orders(p)};
    if (pclose(p) != 0 || d.orders.empty()) throw std::runtime_error("could not read " + path);
    const auto dash = d.name.find("aggTrades-");
    if (dash != std::string::npos) d.name = d.name.substr(dash + 10, 10);
    return d;
}

struct Candidate { std::string strategy; Settings s; bool touch; FlowFilter f{}; };

inline constexpr double kSecond = 1.0 / 3600;                    // the strategies count time in hours here

inline std::vector<Candidate> candidates() {
    std::vector<Candidate> out;
    Settings base; base.markout_delay = kSecond; base.memory = 10 * kSecond;
    {   Settings s = base; s.max_inventory = 10; out.push_back({"join the touch", s, true}); }
    // The touch, stepping back from one-sided flow: an imbalance rule, a sweep rule, or both.
    {   Settings s = base; s.max_inventory = 10;
        const long long windows[] = {100000, 1000000, 5000000};
        const double limits[] = {0.5, 2, 5, 20};
        const long long cooldowns[] = {100000, 1000000, 5000000};
        for (long long w : windows) for (double m : limits) {
            FlowFilter f; f.window_us = w; f.max_imbalance = m;
            out.push_back({"step back from toxic flow", s, true, f});
            for (long long c : cooldowns) { f.pull_on_sweep = true; f.cooldown_us = c; out.push_back({"step back from toxic flow", s, true, f}); }
        }
        for (long long c : cooldowns) { FlowFilter f; f.pull_on_sweep = true; f.cooldown_us = c; out.push_back({"step back from toxic flow", s, true, f}); }
    }
    for (double g : {1e-6, 3e-6, 1e-5, 3e-5, 1e-4, 3e-4, 1e-3, 3e-3}) {
        Settings s = base; s.gamma = g;
        out.push_back({"formula", s, false});
        s.manage_inventory = false;
        out.push_back({"symmetric", s, false});
        s.manage_inventory = true;
        for (double widen : {0.5, 1.0, 2.0, 4.0})
            for (double cap : {0.0, 5.0, 20.0}) {
                Settings t = s; t.widen = widen; t.max_inventory = cap;
                out.push_back({"widen by impact", t, false});
            }
    }
    return out;
}

inline std::vector<double> profits(const std::vector<HourResult>& h) {
    std::vector<double> p;
    for (const HourResult& x : h) p.push_back(x.profit);
    return p;
}
inline double sharpe(const std::vector<HourResult>& h) {
    const auto p = profits(h);
    const double sd = p.size() > 1 ? stdev(p) : 0;
    return sd > 0 ? mean(p) / sd : (mean(p) > 0 ? 1e9 : mean(p) < 0 ? -1e9 : 0);
}

struct Totals { double profit = 0, notional = 0, fills = 0, spread = 0, max_inv = 0; std::array<double, 3> markout{}; };
inline Totals totals(const std::vector<HourResult>& h) {
    Totals t;
    for (const HourResult& x : h) {
        t.profit += x.profit; t.notional += x.notional; t.fills += x.fills; t.spread += x.spread_earned;
        t.max_inv = std::max(t.max_inv, x.max_inventory);
        for (std::size_t k = 0; k < 3; ++k) t.markout[k] += x.markout[k];
    }
    return t;
}
inline double bps(double x, double notional) { return notional > 0 ? x / notional * 1e4 : 0; }
inline double per_btc(double x, double btc) { return btc > 0 ? x / btc : 0; }

// Walking forward: tune on `tune` days, test on the next `test`, then move on by `test` days, so every
// test day is out of sample and each is tested exactly once.
struct Fold { std::size_t tune_begin, test_begin, test_end; };
inline std::vector<Fold> walk_forward(std::size_t days, std::size_t tune, std::size_t test) {
    std::vector<Fold> out;
    if (tune == 0 || test == 0) return out;
    for (std::size_t b = 0; b + tune + test <= days; b += test) out.push_back({b, b + tune, b + tune + test});
    return out;
}

// How much the price moved in a day: the standard deviation of five-minute log returns of the last trade
// price, scaled to a year (365 days, since Bitcoin trades every day).
inline double day_volatility(std::span<const RealOrder> day) {
    constexpr long long kStep = 300000000;                // five minutes in microseconds
    if (day.empty()) return 0;
    double sum = 0, last = 0, prev = 0;
    long long boundary = (day.front().us / kStep + 1) * kStep;
    int n = 0;
    for (const RealOrder& o : day) {
        while (o.us >= boundary) {
            if (prev > 0 && last > 0) { const double r = std::log(last / prev); sum += r * r; ++n; }
            if (last > 0) prev = last;
            boundary += kStep;
        }
        last = (double)o.last;
    }
    return n > 0 ? std::sqrt(sum / n * (365.0 * 288)) : 0;
}
