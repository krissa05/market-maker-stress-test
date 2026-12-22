// Real market orders, rebuilt from Binance's public aggTrades files.
// One line of a file: trade id, price, quantity, first id, last id, time in microseconds, buyer was maker, best match
#pragma once
#include "hawkes.hpp"
#include <cstdio>
#include <cstdlib>
#include <istream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

struct MarketOrder { long long us; int side; double price; };   // price = its last trade

// Reads a day of trades. A big order that hits several price levels appears as several lines, so lines on
// the same side within the same millisecond are merged into one order.
inline std::vector<MarketOrder> read_agg_trades(std::istream& in) {
    std::vector<MarketOrder> out;
    std::string line;
    while (std::getline(in, line)) {
        double price; long long us; char maker[8];
        if (std::sscanf(line.c_str(), "%*[^,],%lf,%*[^,],%*[^,],%*[^,],%lld,%7[^,]", &price, &us, maker) != 3)
            throw std::runtime_error("unexpected line: " + line);
        const int side = (maker[0] == 'T' || maker[0] == 't') ? -1 : 1;   // the buyer waited, so a seller traded
        if (!out.empty() && out.back().us / 1000 == us / 1000 && out.back().side == side) out.back().price = price;
        else out.push_back({us, side, price});
    }
    return out;
}
// The two neighbouring hours with the fewest orders. Activity changes through the day, and a changing
// rate can look like clustering, so quiet and steady hours give the cleaner test.
inline std::vector<MarketOrder> quietest_two_hours(const std::vector<MarketOrder>& day) {
    constexpr long long kHour = 3600000000LL;
    int count[24] = {};
    for (const auto& o : day) ++count[o.us / kHour % 24];
    int best = 0;
    for (int h = 0; h < 23; ++h) if (count[h] + count[h + 1] < count[best] + count[best + 1]) best = h;
    std::vector<MarketOrder> out;
    for (const auto& o : day) if (const auto h = o.us / kHour % 24; h == best || h == best + 1) out.push_back(o);
    return out;
}

// Compares price changes with the order flow over windows of the given length.
struct FlowAndPrice {
    double r2;                                            // of regressing the price change on (buy orders - sell orders)
    double move_per_order;                                // typical price move per order: volatility / sqrt(orders)
};
inline FlowAndPrice flow_and_price(const std::vector<MarketOrder>& orders, double window_seconds) {
    struct Window { double net = 0, last = 0; };
    std::map<long long, Window> windows;
    for (const auto& o : orders) {
        Window& w = windows[(long long)((double)(o.us - orders[0].us) / 1e6 / window_seconds)];
        w.net += o.side; w.last = o.price;
    }
    double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0, before = orders[0].price;
    for (const auto& [_, w] : windows) {
        const double x = w.net, y = w.last - before;
        before = w.last;
        ++n; sx += x; sy += y; sxx += x * x; sxy += x * y; syy += y * y;
    }
    const double cxy = sxy - sx * sy / n;
    return {cxy * cxy / ((sxx - sx * sx / n) * (syy - sy * sy / n)), std::sqrt(syy / (double)orders.size())};
}
