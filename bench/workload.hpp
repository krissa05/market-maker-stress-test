// Synthetic order flow, generated before any timing starts.
#pragma once
#include "array_book.hpp"
#include "map_book.hpp"
#include <algorithm>
#include <random>
#include <vector>

struct Event { enum Kind { Limit, Cancel, Market } kind; Order o; };
struct Workload { const char* name; std::vector<Event> setup, timed; std::size_t live_at_end; };
constexpr Px kMinPx = 1, kMaxPx = 20000;
constexpr int kEvents = 2000000;

template <class Book> void apply(Book& b, const Event& e, std::vector<Fill>& f) {
    if (e.kind == Event::Limit) b.limit(e.o, f);
    else if (e.kind == Event::Cancel) b.cancel(e.o.id);
    else b.market(e.o, f);
}

// The event mix of the handbook's bench.cpp, so results can be compared with it.
inline Workload handbook() {
    Workload w{"handbook mix", {}, {}, 0}; w.timed.reserve(kEvents);
    std::mt19937_64 g(1); MapBook b; std::vector<Fill> f;
    for (int i = 0; i < kEvents; ++i) {
        const int u = (int)(g() % 100);
        const Side s = g() % 2 ? Side::Buy : Side::Sell;
        const Px off = 1 + (Px)(g() % 50);
        Order o{(Id)i + 1, s, s == Side::Buy ? 10000 - off : 10000 + off, (Qty)(1 + g() % 10)};
        if (u >= 50 && u < 92) o.id = i > 1000 ? (Id)i - g() % 1000 : 1;
        w.timed.push_back({u < 50 ? Event::Limit : u < 92 ? Event::Cancel : Event::Market, o});
        f.clear(); apply(b, w.timed.back(), f);
    }
    w.live_at_end = b.size();
    return w;
}

// Steady flow: the number of live orders hovers around `target`, every cancel hits a live order, 6% of
// events are market orders, and new orders cluster near a mid-price that drifts one tick at a time.
inline Workload steady(const char* name, std::size_t target, double mean_offset) {
    Workload w{name, {}, {}, 0}; w.timed.reserve(kEvents);
    std::mt19937_64 g(2); std::geometric_distribution<int> offset(1.0 / mean_offset);
    MapBook b; std::vector<Fill> f; std::vector<Id> ids;  // ids may include filled orders; skipped below
    Px mid = 10000; Id next = 0;
    while (w.timed.size() < (std::size_t)kEvents) {
        if (g() % 100 == 0) mid += g() % 2 ? 1 : -1;
        const Side s = g() % 2 ? Side::Buy : Side::Sell;
        const bool filling = w.timed.empty() && b.size() < target;
        const int u = (int)(g() % 100), add_below = b.size() < target ? 60 : 40;
        Event e{Event::Limit, {++next, s, 0, (Qty)(1 + g() % 10)}};
        if (filling || u < add_below) {
            const Px off = std::min<Px>(1 + offset(g), 5000);
            e.o.px = s == Side::Buy ? mid - off : mid + off;
            ids.push_back(e.o.id);
        } else if (u < 94) {
            e.kind = Event::Cancel;
            bool live = false;
            while (!live && !ids.empty()) {
                std::swap(ids[g() % ids.size()], ids.back());
                e.o.id = ids.back(); ids.pop_back();
                live = b.cancel(e.o.id);
            }
            if (!live) continue;
        } else { e.kind = Event::Market; e.o.qty *= 3; }
        (filling ? w.setup : w.timed).push_back(e);
        if (e.kind != Event::Cancel) { f.clear(); apply(b, e, f); }
    }
    w.live_at_end = b.size();
    return w;
}
