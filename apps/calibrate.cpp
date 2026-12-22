// Step 4. Fits the order flow of real trades and saves what the simulator needs.
// Usage: calibrate results data/quiet-*.csv      (writes calibration.csv and qq.csv)
//
// Each file holds two hours. The model is fitted on the first hour and judged on the second.
#include "stats.hpp"
#include "trades.hpp"
#include <filesystem>
#include <fstream>

std::vector<MarketOrder> read_quiet_hours(const char* path) {
    std::ifstream in(path);
    std::string line;
    std::vector<MarketOrder> out;
    std::getline(in, line);                               // header
    while (std::getline(in, line)) {
        MarketOrder o{};
        if (std::sscanf(line.c_str(), "%lld,%d,%lf", &o.us, &o.side, &o.price) != 3) throw std::runtime_error("bad line in " + std::string(path));
        out.push_back(o);
    }
    if (out.size() < 1000) throw std::runtime_error("too few orders in " + std::string(path));
    return out;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::puts("usage: calibrate <output folder> <quiet-hours.csv>..."); return 1; }
    const std::string folder = argv[1];
    std::ofstream out(folder + "/calibration.csv"), qq(folder + "/qq.csv");
    qq << "date,expected,hawkes,poisson\n";
    out << "date,orders,rate_per_second,self,cross,beta_over_rate,r2_flow,gain_per_event,gain_low,gain_high,ks_hawkes,ks_poisson,ks_p_hawkes,move_per_order\n";
    std::printf("%-12s %7s %6s | %5s %5s %9s | %6s | %-26s | %s\n", "date", "orders", "per s", "self", "cross", "beta/rate",
                "R2", "gain over Poisson, held out", "KS distance: Hawkes, Poisson");
    for (int f = 2; f < argc; ++f) {
        const auto orders = read_quiet_hours(argv[f]);
        const long long hour = 3600000000LL, start = orders[0].us / hour * hour;
        std::vector<Tick> ticks;
        std::size_t train = 0;
        for (const auto& o : orders) {
            ticks.push_back({(double)(o.us - start) / 1e6, o.side});
            if (o.us < start + hour) ++train;
        }
        const Hawkes h = fit(std::span(ticks).first(train), 0);
        const double rate = (double)train / 3600;
        const Hawkes poisson{rate, 0, 0, 1};

        // Held-out score per event, in blocks of 200 events so that neighbours need not be independent.
        std::vector<double> gains, blocks;
        walk(h, ticks, 0, [&](std::size_t, double r, double e) { gains.push_back(std::log(r) - e); });
        walk(poisson, ticks, 0, [&](std::size_t i, double r, double e) { gains[i] -= std::log(r) - e; });
        for (std::size_t i = train; i + 200 <= gains.size(); i += 200) blocks.push_back(mean(std::span(gains).subspan(i, 200)));
        const Interval gain = mean_interval(blocks);
        const auto res = residuals(h, ticks, 0, train), res0 = residuals(poisson, ticks, 0, train);
        const KsTest ks = ks_exponential(res), ks0 = ks_exponential(res0);
        const auto [r2, move] = flow_and_price(orders, 10);
        const std::string date = std::filesystem::path(argv[f]).stem().string().substr(6);
        std::printf("%-12s %7zu %6.2f | %5.3f %5.3f %9.1f | %6.3f | %5.2f [%.2f, %.2f] %10s | %.3f, %.3f\n", date.c_str(), orders.size(),
                    rate, h.self, h.cross, h.beta / rate, r2, gain.value, gain.low, gain.high, "", ks.distance, ks0.distance);
        out << date << ',' << orders.size() << ',' << rate << ',' << h.self << ',' << h.cross << ',' << h.beta / rate << ',' << r2 << ','
            << gain.value << ',' << gain.low << ',' << gain.high << ',' << ks.distance << ',' << ks0.distance << ',' << ks.p_value << ',' << move << '\n';
        for (int i = 1; i < 100; ++i) {                   // quantiles for the QQ plot
            const double q = i / 100.0;
            qq << date << ',' << -std::log(1 - q) << ',' << quantile(res, q) << ',' << quantile(res0, q) << '\n';
        }
    }
}
