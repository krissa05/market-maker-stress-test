// A random but exchange-like stream of requests, for the pipeline's tests and speed test.
// New orders cluster near a mid-price that drifts, so most of them wait in the book; the rest of the mix is
// cancels, modifies and market orders, as on a busy venue where most orders are cancelled before they trade.
#pragma once
#include "protocol.hpp"
#include <algorithm>
#include <random>
#include <vector>

inline std::vector<Inbound> request_flow(std::size_t n, std::uint64_t seed, Px mid = 10000) {
    std::mt19937_64 g(seed);
    std::geometric_distribution<int> offset(0.1);         // mean distance from the mid: about 10 ticks
    std::vector<Inbound> out;
    out.reserve(n);
    std::vector<Id> recent;                               // ids that may still be live
    Id next = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (g() % 64 == 0) mid += g() % 2 ? 1 : -1;
        const int u = (int)(g() % 100);
        Inbound r{};
        r.side = g() % 2 ? Side::Buy : Side::Sell;
        r.owner = (Owner)(g() % 9);                       // 0 = anonymous, 1..8 = eight trading firms
        r.qty = 1 + (Qty)(g() % 10);
        if (u < 55 || recent.empty()) {
            const int t = (int)(g() % 100);
            r.type = Request::New;
            r.tif = t < 80 ? Tif::Gtc : t < 88 ? Tif::Ioc : t < 92 ? Tif::Fok : Tif::PostOnly;
            r.id = ++next;
            const Px off = 1 + (Px)offset(g);
            r.px = r.side == Side::Buy ? mid - off + (t >= 80 && t < 92 ? 2 * off : 0)   // IOC and FOK aim to trade
                                       : mid + off - (t >= 80 && t < 92 ? 2 * off : 0);
            recent.push_back(r.id);
            if (recent.size() > 50000) recent.erase(recent.begin(), recent.begin() + 25000);
        } else if (u < 85) {
            r.type = Request::Cancel;
            const std::size_t k = g() % recent.size();
            r.id = recent[k];
            recent[k] = recent.back(); recent.pop_back();
        } else if (u < 92) {
            r.type = Request::Modify;
            r.id = recent[g() % recent.size()];
            r.px = mid + (Px)(g() % 21) - 10;
        } else {
            r.type = Request::Market;
            r.id = ++next;
            r.qty *= 3;
        }
        r.px = std::max<Px>(1, r.px);
        out.push_back(r);
    }
    return out;
}
