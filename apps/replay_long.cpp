// The strategies on months of real Bitcoin trades, walking forward: choose each strategy's settings on 14
// days, test them on the next 7, move on 7 days and choose again. Every test day is out of sample and is
// tested exactly once. Days are read one at a time, so memory holds one day of orders plus hourly results.
// Usage: replay_long [--tune 14] [--test 7] day1.zip day2.zip ...      (days in date order)
// Writes results/replay_long_summary.txt, replay_long_days.csv, replay_long_choices.csv and
// replay_long_numbers.tex (the numbers the paper quotes).
#include "replay_runs.hpp"
#include <atomic>
#include <cstring>
#include <map>
#include <thread>

// Runs f(0) ... f(n - 1) on all cores.
template <class F> void parallel(std::size_t n, F f) {
    std::atomic<std::size_t> next{0};
    std::vector<std::jthread> t;
    for (unsigned c = 0; c < std::max(1u, std::thread::hardware_concurrency()); ++c)
        t.emplace_back([&] { for (std::size_t i; (i = next++) < n;) f(i); });
}

struct DaySum { HourResult sum; std::size_t hours = 0; };
DaySum add_up(const std::vector<HourResult>& h) {
    DaySum d;
    for (const HourResult& x : h) {
        d.sum.profit += x.profit; d.sum.notional += x.notional; d.sum.fills += x.fills;
        d.sum.spread_earned += x.spread_earned; d.sum.max_inventory = std::max(d.sum.max_inventory, x.max_inventory);
        for (std::size_t k = 0; k < 3; ++k) d.sum.markout[k] += x.markout[k];
    }
    d.hours = h.size();
    return d;
}

// The fill rules and quote delays every chosen setting is tested with. Index 1 is the main case.
struct Config { bool touch; long long latency_us; };
const Config kConfigs[] = {{false, 0}, {false, 1000}, {false, 10000}, {false, 100000},
                           {true, 0},  {true, 1000},  {true, 10000},  {true, 100000}};
constexpr std::size_t kMain = 1, kConfigCount = 8;

ReplayOptions options_for(const Candidate& c, const Config& k) {
    ReplayOptions o;
    o.join_touch = c.touch; o.filter = c.f; o.fill_on_touch = k.touch; o.latency_us = k.latency_us;
    return o;
}

std::string describe(const Candidate& c) {
    char b[160];
    const Settings& s = c.s;
    if (c.f.on()) std::snprintf(b, sizeof b, "cap %g, window %lld ms, limit %g BTC, cooldown %lld ms%s", s.max_inventory,
                                c.f.window_us / 1000, c.f.max_imbalance, c.f.cooldown_us / 1000, c.f.pull_on_sweep ? "" : " (no sweep rule)");
    else if (c.touch) std::snprintf(b, sizeof b, "cap %g", s.max_inventory);
    else std::snprintf(b, sizeof b, "gamma %g, widen %g, cap %g", s.gamma, s.widen, s.max_inventory);
    return b;
}

int main(int argc, char** argv) {
    std::size_t tune = 14, test = 7;
    int first = 1;
    while (first + 1 < argc && argv[first][0] == '-') {
        if (!std::strcmp(argv[first], "--tune")) tune = (std::size_t)std::atoi(argv[first + 1]);
        else if (!std::strcmp(argv[first], "--test")) test = (std::size_t)std::atoi(argv[first + 1]);
        else break;
        first += 2;
    }
    const std::vector<std::string> paths(argv + first, argv + argc);
    const auto folds = walk_forward(paths.size(), tune, test);
    if (folds.empty()) { std::fprintf(stderr, "need at least %zu days\n", tune + test); return 1; }

    const auto all = candidates();
    std::vector<std::string> strategies;                          // in the order they first appear
    for (const Candidate& c : all)
        if (std::find(strategies.begin(), strategies.end(), c.strategy) == strategies.end()) strategies.push_back(c.strategy);

    // 1. Every candidate on every day, main case only. One day in memory at a time.
    struct DayInfo { std::string name; std::size_t orders = 0; double vol = 0; };
    std::vector<DayInfo> info(paths.size());
    std::vector<std::vector<std::vector<HourResult>>> main_hours(paths.size(), std::vector<std::vector<HourResult>>(all.size()));
    for (std::size_t d = 0; d < paths.size(); ++d) {
        const Day day = load(paths[d]);
        info[d] = {day.name, day.orders.size(), day_volatility(day.orders)};
        parallel(all.size(), [&](std::size_t i) { main_hours[d][i] = replay_day(day.orders, all[i].s, options_for(all[i], kConfigs[kMain])); });
        std::fprintf(stderr, "choose %s: %zu orders, volatility %.0f%%\n", day.name.c_str(), day.orders.size(), 100 * info[d].vol);
    }

    // 2. In each fold, each strategy keeps the candidate with the best hourly profit over its standard deviation
    //    on the tuning days.
    std::vector<std::map<std::string, std::size_t>> chosen(folds.size());
    for (std::size_t k = 0; k < folds.size(); ++k) {
        std::map<std::string, double> best_score;
        for (std::size_t i = 0; i < all.size(); ++i) {
            std::vector<HourResult> h;
            for (std::size_t d = folds[k].tune_begin; d < folds[k].test_begin; ++d)
                h.insert(h.end(), main_hours[d][i].begin(), main_hours[d][i].end());
            const double s = sharpe(h);
            auto it = best_score.find(all[i].strategy);
            if (it == best_score.end() || s > it->second) { best_score[all[i].strategy] = s; chosen[k][all[i].strategy] = i; }
        }
    }

    // 3. Test the chosen settings on their fold's test days, with every fill rule and delay.
    //    result[strategy][config][day]
    std::map<std::string, std::vector<std::vector<DaySum>>> result;
    for (const auto& s : strategies) result[s].assign(kConfigCount, std::vector<DaySum>(paths.size()));
    for (std::size_t k = 0; k < folds.size(); ++k)
        for (std::size_t d = folds[k].test_begin; d < folds[k].test_end; ++d) {
            for (const auto& s : strategies) result[s][kMain][d] = add_up(main_hours[d][chosen[k][s]]);
            const Day day = load(paths[d]);
            parallel(strategies.size() * kConfigCount, [&](std::size_t j) {
                const auto& s = strategies[j / kConfigCount];
                const std::size_t c = j % kConfigCount;
                if (c == kMain) return;
                const Candidate& cand = all[chosen[k].at(s)];      // at(), unlike [], is safe from many threads
                result.at(s)[c][d] = add_up(replay_day(day.orders, cand.s, options_for(cand, kConfigs[c])));
            });
            std::fprintf(stderr, "test %s (fold %zu)\n", day.name.c_str(), k + 1);
        }

    // 4. Write it all out.
    std::FILE* sum = std::fopen("results/replay_long_summary.txt", "w");
    std::FILE* days_csv = std::fopen("results/replay_long_days.csv", "w");
    std::FILE* choices = std::fopen("results/replay_long_choices.csv", "w");
    std::FILE* tex = std::fopen("results/replay_long_numbers.tex", "w");
    if (!sum || !days_csv || !choices || !tex) { std::fprintf(stderr, "cannot write to results/\n"); return 1; }
    const auto both = [&](const char* fmt, auto... a) { std::printf(fmt, a...); std::fprintf(sum, fmt, a...); };
    const auto macro = [&](const std::string& name, double v, int digits) { std::fprintf(tex, "\\newcommand{\\%s}{%.*f}\n", name.c_str(), digits, v); };
    const std::map<std::string, std::string> short_name{{"formula", "Formula"}, {"join the touch", "Touch"},
                                                        {"symmetric", "Symmetric"}, {"widen by impact", "Widen"},
                                                        {"step back from toxic flow", "StepBack"}};
    const double unit = ReplayOptions{}.unit;

    std::vector<std::size_t> test_days;
    for (const Fold& f : folds) for (std::size_t d = f.test_begin; d < f.test_end; ++d) test_days.push_back(d);
    std::size_t test_orders = 0;
    for (std::size_t d : test_days) test_orders += info[d].orders;

    std::fprintf(choices, "fold,tune_first,tune_last,test_first,test_last,strategy,settings\n");
    for (std::size_t k = 0; k < folds.size(); ++k)
        for (const auto& s : strategies)
            std::fprintf(choices, "%zu,%s,%s,%s,%s,%s,\"%s\"\n", k + 1, info[folds[k].tune_begin].name.c_str(),
                         info[folds[k].test_begin - 1].name.c_str(), info[folds[k].test_begin].name.c_str(),
                         info[folds[k].test_end - 1].name.c_str(), s.c_str(), describe(all[chosen[k][s]]).c_str());

    std::fprintf(days_csv, "date,volatility,orders,strategy,fill_rule,latency_us,hours,profit,notional,fills,spread_earned,markout_1s,markout_10s,markout_60s,max_inventory\n");
    for (std::size_t d : test_days)
        for (const auto& s : strategies)
            for (std::size_t c = 0; c < kConfigCount; ++c) {
                const DaySum& x = result[s][c][d];
                std::fprintf(days_csv, "%s,%.4f,%zu,%s,%s,%lld,%zu,%.6f,%.4f,%.4f,%.6f,%.6f,%.6f,%.6f,%.3f\n", info[d].name.c_str(),
                             info[d].vol, info[d].orders, s.c_str(), kConfigs[c].touch ? "touch" : "through", kConfigs[c].latency_us,
                             x.hours, x.sum.profit, x.sum.notional, x.sum.fills, x.sum.spread_earned, x.sum.markout[0],
                             x.sum.markout[1], x.sum.markout[2], x.sum.max_inventory);
            }

    // Totals over a set of days; the interval for dollars per hour is over days, since hours in a day move together.
    struct Agg { HourResult t; std::size_t hours = 0; std::vector<double> per_hour_by_day; };
    const auto aggregate = [&](const std::string& s, std::size_t c, const std::vector<std::size_t>& ds) {
        Agg a;
        for (std::size_t d : ds) {
            const DaySum& x = result.at(s)[c][d];
            a.t.profit += x.sum.profit; a.t.notional += x.sum.notional; a.t.fills += x.sum.fills; a.t.spread_earned += x.sum.spread_earned;
            for (std::size_t m = 0; m < 3; ++m) a.t.markout[m] += x.sum.markout[m];
            a.hours += x.hours;
            if (x.hours) a.per_hour_by_day.push_back(x.sum.profit / (double)x.hours);
        }
        return a;
    };

    both("Replay of real BTCUSDT trades, walking forward: choose on %zu days, test on the next %zu, %zu times.\n", tune, test, folds.size());
    both("Test days: %zu, %s to %s, %.1f million market orders. Quote size %.3f BTC, one-cent tick.\n\n", test_days.size(),
         info[test_days.front()].name.c_str(), info[test_days.back()].name.c_str(), test_orders / 1e6, unit);
    both("%-26s %-7s %7s %8s %9s %8s | %8s %8s %8s %8s %8s | %9s\n", "strategy", "fills", "delay", "BTC/hour",
         "$ / hour", "+-95%", "spread", "1s", "10s", "60s", "net", "break-even");
    double best_touch_rule = -1e9;
    macro("LongTestDays", (double)test_days.size(), 0);
    macro("LongFolds", (double)folds.size(), 0);
    macro("LongTuneDays", (double)tune, 0);
    macro("LongTestWindow", (double)test, 0);
    macro("LongTestOrders", test_orders / 1e6, 1);
    for (std::size_t c = 0; c < kConfigCount; ++c)
        for (const auto& s : strategies) {
            const Agg a = aggregate(s, c, test_days);
            const double btc = a.t.fills * unit;
            const Interval m = mean_interval(a.per_hour_by_day);
            if (kConfigs[c].touch) best_touch_rule = std::max(best_touch_rule, bps(a.t.profit, a.t.notional));
            if (c == kMain) {
                const std::string n = "Long" + short_name.at(s);
                macro(n + "Spread", per_btc(a.t.spread_earned, btc), 2);
                macro(n + "Move", per_btc(a.t.spread_earned - a.t.markout[1], btc), 2);
                macro(n + "Net", per_btc(a.t.profit, btc), 2);
                macro(n + "BreakEven", -bps(a.t.profit, a.t.notional), 2);
                macro(n + "LossPerHour", -m.value, 2);
                macro(n + "BtcPerHour", btc / (double)a.hours, 3);
            }
            both("%-26s %-7s %5lldms %8.3f %9.3f %8.3f | %8.2f %8.2f %8.2f %8.2f %8.2f | %7.4fbp\n", s.c_str(),
                 kConfigs[c].touch ? "touch" : "through", kConfigs[c].latency_us / 1000, btc / (double)a.hours, m.value,
                 m.value - m.low, per_btc(a.t.spread_earned, btc), per_btc(a.t.markout[0], btc), per_btc(a.t.markout[1], btc),
                 per_btc(a.t.markout[2], btc), per_btc(a.t.profit, btc), bps(a.t.profit, a.t.notional));
        }
    macro("LongBestTouchRuleRebate", -best_touch_rule, 2);

    // Quiet, normal and busy days: the test days split into thirds by how much the price moved.
    std::vector<std::size_t> by_vol = test_days;
    std::sort(by_vol.begin(), by_vol.end(), [&](std::size_t a, std::size_t b) { return info[a].vol < info[b].vol; });
    const char* third_name[] = {"Quiet", "Normal", "Busy"};
    both("%s", "\nBy how much the price moved that day (strict rule, 1 ms). Volatility is annualised, from five-minute returns.\n");
    both("%-26s %-8s %16s %8s %9s %8s %8s\n", "strategy", "days", "volatility", "BTC/hour", "$ / hour", "net", "break-even");
    for (int g = 0; g < 3; ++g) {
        const std::size_t lo = by_vol.size() * g / 3, hi = by_vol.size() * (g + 1) / 3;
        const std::vector<std::size_t> ds(by_vol.begin() + lo, by_vol.begin() + hi);
        macro(std::string("LongVol") + third_name[g] + "Low", 100 * info[ds.front()].vol, 0);
        macro(std::string("LongVol") + third_name[g] + "High", 100 * info[ds.back()].vol, 0);
        for (const auto& s : strategies) {
            const Agg a = aggregate(s, kMain, ds);
            const double btc = a.t.fills * unit;
            macro("Long" + short_name.at(s) + "Net" + third_name[g], per_btc(a.t.profit, btc), 2);
            both("%-26s %-8s %7.0f%% - %4.0f%% %8.3f %9.3f %8.2f %7.4fbp\n", s.c_str(), third_name[g], 100 * info[ds.front()].vol,
                 100 * info[ds.back()].vol, btc / (double)a.hours, a.t.profit / (double)a.hours, per_btc(a.t.profit, btc),
                 bps(a.t.profit, a.t.notional));
        }
    }

    // Month by month, and how many test weeks made money.
    both("\nNet dollars per bitcoin by month (strict rule, 1 ms)\n%-26s", "strategy");
    std::vector<std::string> months;
    for (std::size_t d : test_days) {
        const std::string m = info[d].name.substr(0, 7);
        if (months.empty() || months.back() != m) months.push_back(m);
    }
    for (const auto& m : months) both(" %8s", m.c_str());
    both("%s", " | weeks with a profit\n");
    for (const auto& s : strategies) {
        both("%-26s", s.c_str());
        for (const auto& m : months) {
            std::vector<std::size_t> ds;
            for (std::size_t d : test_days) if (info[d].name.compare(0, 7, m) == 0) ds.push_back(d);
            const Agg a = aggregate(s, kMain, ds);
            both(" %8.2f", per_btc(a.t.profit, a.t.fills * unit));
        }
        std::size_t positive = 0;
        for (const Fold& f : folds) {
            std::vector<std::size_t> ds;
            for (std::size_t d = f.test_begin; d < f.test_end; ++d) ds.push_back(d);
            positive += aggregate(s, kMain, ds).t.profit > 0;
        }
        macro("Long" + short_name.at(s) + "WeeksPositive", (double)positive, 0);
        both(" | %zu of %zu\n", positive, folds.size());
    }
    both("%s", "\nDollars per bitcoin traded, as in replay_summary.txt. Settings are chosen afresh for every test week, on the\n"
         "two weeks before it; results/replay_long_choices.csv lists every choice.\n");
    std::fclose(sum); std::fclose(days_csv); std::fclose(choices); std::fclose(tex);
}
