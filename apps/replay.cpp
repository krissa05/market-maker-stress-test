// The strategies on real Bitcoin trades: every order of whole days, at Binance's real one-cent tick.
// Usage: replay [--tune N] day1.zip day2.zip ...      (default N = 2)
//   The first N days choose each strategy's settings; the rest only test them, so the test numbers are
//   out of sample. Every hour is traded with the formula calibrated on the hour before.
// Writes results/replay_hours.csv and results/replay_summary.txt.
#include "replay.hpp"
#include "stats.hpp"
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <thread>

struct Day { std::string name; std::vector<RealOrder> orders; };

// Reads a .zip from Binance's archive (with unzip, or Python's zip reader where unzip is missing) or a plain .csv.
Day load(const std::string& path) {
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

constexpr double kSecond = 1.0 / 3600;                    // the strategies count time in hours here

std::vector<Candidate> candidates() {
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

// Hourly results of one candidate over some days, run on all cores.
std::vector<HourResult> run_days(const std::vector<Day>& days, const Candidate& c, ReplayOptions o) {
    o.join_touch = c.touch;
    o.filter = c.f;
    std::vector<std::vector<HourResult>> each(days.size());
    {   std::vector<std::jthread> t;
        for (std::size_t i = 0; i < days.size(); ++i) t.emplace_back([&, i] { each[i] = replay_day(days[i].orders, c.s, o); });
    }
    std::vector<HourResult> out;
    for (auto& e : each) out.insert(out.end(), e.begin(), e.end());
    return out;
}
std::vector<double> profits(const std::vector<HourResult>& h) {
    std::vector<double> p;
    for (const HourResult& x : h) p.push_back(x.profit);
    return p;
}
double sharpe(const std::vector<HourResult>& h) {
    const auto p = profits(h);
    const double sd = p.size() > 1 ? stdev(p) : 0;
    return sd > 0 ? mean(p) / sd : (mean(p) > 0 ? 1e9 : mean(p) < 0 ? -1e9 : 0);
}

struct Totals { double profit = 0, notional = 0, fills = 0, spread = 0, max_inv = 0; std::array<double, 3> markout{}; };
Totals totals(const std::vector<HourResult>& h) {
    Totals t;
    for (const HourResult& x : h) {
        t.profit += x.profit; t.notional += x.notional; t.fills += x.fills; t.spread += x.spread_earned;
        t.max_inv = std::max(t.max_inv, x.max_inventory);
        for (std::size_t k = 0; k < 3; ++k) t.markout[k] += x.markout[k];
    }
    return t;
}
double bps(double x, double notional) { return notional > 0 ? x / notional * 1e4 : 0; }
double per_btc(double x, double btc) { return btc > 0 ? x / btc : 0; }

int main(int argc, char** argv) {
    int tune = 2, first = 1;
    if (argc > 2 && !std::strcmp(argv[1], "--tune")) { tune = std::atoi(argv[2]); first = 3; }
    std::vector<Day> tuning, testing;
    for (int i = first; i < argc; ++i) {
        Day d = load(argv[i]);
        std::fprintf(stderr, "%s: %zu market orders\n", d.name.c_str(), d.orders.size());
        (i - first < tune ? tuning : testing).push_back(std::move(d));
    }
    if (tuning.empty() || testing.empty()) { std::fprintf(stderr, "need tuning days and testing days\n"); return 1; }

    // 1. On the tuning days, keep each strategy's best settings by hourly profit over its standard deviation.
    ReplayOptions opt;
    const auto all = candidates();
    std::vector<double> score(all.size());
    {   const unsigned cores = std::max(2u, std::thread::hardware_concurrency()) / 2;   // run_days adds a thread per day
        std::vector<std::jthread> t;
        for (unsigned c = 0; c < cores; ++c)
            t.emplace_back([&, c] { for (std::size_t i = c; i < all.size(); i += cores) score[i] = sharpe(run_days(tuning, all[i], opt)); });
    }
    std::map<std::string, std::pair<Candidate, double>> best;
    for (std::size_t i = 0; i < all.size(); ++i) {
        auto it = best.find(all[i].strategy);
        if (it == best.end() || score[i] > it->second.second) best[all[i].strategy] = {all[i], score[i]};
    }

    // 2. Test the chosen settings on the other days, with both fill rules and several delays.
    std::FILE* csv = std::fopen("results/replay_hours.csv", "w");
    std::FILE* sum = std::fopen("results/replay_summary.txt", "w");
    std::FILE* tex = std::fopen("results/replay_numbers.tex", "w");     // the numbers the paper quotes
    if (!csv || !sum || !tex) { std::fprintf(stderr, "cannot write to results/\n"); return 1; }
    const auto macro = [&](const std::string& name, double v, int digits) { std::fprintf(tex, "\\newcommand{\\%s}{%.*f}\n", name.c_str(), digits, v); };
    const std::map<std::string, std::string> short_name{{"formula", "Formula"}, {"join the touch", "Touch"},
                                                        {"symmetric", "Symmetric"}, {"widen by impact", "Widen"},
                                                        {"step back from toxic flow", "StepBack"}};
    std::size_t test_orders = 0;
    for (const Day& d : testing) test_orders += d.orders.size();
    macro("ReplayTestDays", (double)testing.size(), 0);
    macro("ReplayTestOrders", (double)test_orders / 1e6, 2);
    double best_touch_rule = -1e9;
    std::fprintf(csv, "strategy,fill_rule,latency_us,hour,profit,notional,fills,spread_earned,markout_1s,markout_10s,markout_60s,max_inventory\n");
    const auto both = [&](const char* fmt, auto... a) { std::printf(fmt, a...); std::fprintf(sum, fmt, a...); };
    both("Replay of real BTCUSDT trades: tuned on %zu days (%s to %s), tested on %zu days (%s to %s)\n",
         tuning.size(), tuning.front().name.c_str(), tuning.back().name.c_str(),
         testing.size(), testing.front().name.c_str(), testing.back().name.c_str());
    both("quote size %.3f BTC, one-cent tick, each hour calibrated on the hour before\n\n", opt.unit);
    for (const auto& [name, chosen] : best) {
        const Settings& s = chosen.first.s;
        const FlowFilter& f = chosen.first.f;
        if (f.on()) both("%-26s chosen: inventory cap %g, imbalance window %lld ms limit %g BTC, sweep cooldown %lld ms%s\n",
                         name.c_str(), s.max_inventory, f.window_us / 1000, f.max_imbalance, f.cooldown_us / 1000,
                         f.pull_on_sweep ? "" : " (sweep rule off)");
        else if (chosen.first.touch) both("%-26s chosen: inventory cap %g (nothing to tune)\n", name.c_str(), s.max_inventory);
        else both("%-26s chosen: gamma %g, widen %g, inventory cap %g\n", name.c_str(), s.gamma, s.widen, s.max_inventory);
    }
    both("\n%-26s %-7s %7s %8s %9s %8s | %8s %8s %8s %8s %8s | %9s\n", "strategy", "fills", "delay", "BTC/hour",
         "$ / hour", "+-95%", "spread", "1s", "10s", "60s", "net", "break-even");
    for (bool on_touch : {false, true})
        for (long long latency : {0LL, 1000LL, 10000LL, 100000LL}) {
            ReplayOptions o = opt; o.fill_on_touch = on_touch; o.latency_us = latency;
            for (const auto& [name, chosen] : best) {
                const auto hours = run_days(testing, chosen.first, o);
                const Totals t = totals(hours);
                const auto p = profits(hours);
                const Interval m = mean_interval(p);
                const double btc = t.fills * o.unit;
                if (on_touch) best_touch_rule = std::max(best_touch_rule, bps(t.profit, t.notional));
                if (!on_touch && latency == 1000) {                // the main case: through rule, 1 ms
                    const std::string n = "Replay" + short_name.at(name);
                    macro(n + "Spread", per_btc(t.spread, btc), 2);
                    macro(n + "Move", per_btc(t.spread - t.markout[1], btc), 2);   // adverse move within 10 s
                    macro(n + "Net", per_btc(t.profit, btc), 2);
                    macro(n + "BreakEven", -bps(t.profit, t.notional), 2);       // the rebate needed, in bp
                    macro(n + "LossPerHour", -m.value, 2);
                    macro(n + "BtcPerHour", btc / (double)hours.size(), 3);
                }
                both("%-26s %-7s %5lldms %8.3f %9.3f %8.3f | %8.2f %8.2f %8.2f %8.2f %8.2f | %7.4fbp\n", name.c_str(),
                     on_touch ? "touch" : "through", latency / 1000, btc / (double)hours.size(),
                     m.value, m.value - m.low, per_btc(t.spread, btc), per_btc(t.markout[0], btc),
                     per_btc(t.markout[1], btc), per_btc(t.markout[2], btc), per_btc(t.profit, btc), bps(t.profit, t.notional));
                for (std::size_t i = 0; i < hours.size(); ++i) {
                    const HourResult& h = hours[i];
                    std::fprintf(csv, "%s,%s,%lld,%zu,%.6f,%.4f,%.4f,%.6f,%.6f,%.6f,%.6f,%.3f\n", name.c_str(),
                                 on_touch ? "touch" : "through", latency, i, h.profit, h.notional, h.fills,
                                 h.spread_earned, h.markout[0], h.markout[1], h.markout[2], h.max_inventory);
                }
            }
        }
    both("%s", "\nDollars per bitcoin traded. spread: distance from the mid when we traded. 1s/10s/60s: the same once\n"
         "the mid had moved on for that long, so spread minus adverse selection. net: profit, with inventory valued\n"
         "at the end of each hour. break-even: profit per dollar traded, the largest maker fee that would still\n"
         "leave a profit (1 bp = 0.01%). $ / hour is for quotes of the size above, with a 95% interval over hours.\n");
    macro("ReplayBestTouchRuleRebate", -best_touch_rule, 2);
    std::fclose(csv); std::fclose(sum); std::fclose(tex);
}
