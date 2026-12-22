// Differential test: every book must agree with a slow but obviously correct one, event by event.
// Usage: test_differential [events per seed] [scenario number]   (default: 300000, every scenario)
#include "array_book.hpp"
#include "check.hpp"
#include "map_book.hpp"
#include <cstdlib>
#include <random>

// Reference model: one vector in arrival order, searched from the start for every fill.
class SlowBook {
    std::vector<Order> v_;
    bool live(Id id) const { for (auto& o : v_) if (o.id == id) return true; return false; }
    void match(Order& o, bool any_price, std::vector<Fill>& out) {
        while (o.qty > 0) {
            int best = -1;
            for (int i = 0; i < (int)v_.size(); ++i) {
                if (v_[i].side == o.side) continue;
                const bool buy = o.side == Side::Buy;
                if (!any_price && (buy ? v_[i].px > o.px : v_[i].px < o.px)) continue;
                if (best < 0 || (buy ? v_[i].px < v_[best].px : v_[i].px > v_[best].px)) best = i;
            }
            if (best < 0) return;
            const Qty q = std::min(o.qty, v_[best].qty);
            out.push_back({v_[best].id, o.id, v_[best].px, q});
            o.qty -= q;
            if ((v_[best].qty -= q) == 0) v_.erase(v_.begin() + best);
        }
    }
public:
    bool limit(Order o, std::vector<Fill>& out) {
        if (o.qty <= 0 || o.px <= 0 || live(o.id)) return false;
        match(o, false, out);
        if (o.qty > 0) v_.push_back(o);
        return true;
    }
    bool market(Order o, std::vector<Fill>& out) {
        if (o.qty <= 0 || live(o.id)) return false;
        match(o, true, out);
        return true;
    }
    bool cancel(Id id) {
        for (auto i = v_.begin(); i != v_.end(); ++i) if (i->id == id) { v_.erase(i); return true; }
        return false;
    }
    Px best(Side s) const {
        Px b = 0;
        for (auto& o : v_) if (o.side == s && (!b || (s == Side::Buy ? o.px > b : o.px < b))) b = o.px;
        return b;
    }
    std::size_t size() const { return v_.size(); }
};

struct Scenario { const char* name; Px lo, hi; int limit_pct, market_pct; Id id_range; int passive_pct; };
// Cancels make up the rest of the mix. passive_pct of orders are priced on their own side of the middle, so queues build up.

template <class Book>
bool same(Book& b, const SlowBook& s, bool ok, bool slow_ok, const std::vector<Fill>& f, const std::vector<Fill>& sf) {
    return ok == slow_ok && f == sf && b.size() == s.size() &&
           b.best_bid() == s.best(Side::Buy) && b.best_ask() == s.best(Side::Sell);
}

long g_events = 0, g_fills = 0;

void run_scenario(const Scenario& sc, int events, std::uint64_t seed) {
    std::mt19937_64 g(seed);
    MapBook m; ArrayBook<> a(sc.lo, sc.hi, 4); ArrayBook<StdIndex> h(sc.lo, sc.hi, 4); SlowBook s;
    std::vector<Fill> mf, af, hf, sf;
    std::size_t deepest = 0; long fills = 0;
    const auto step = [&](int kind, const Order& o) {
        mf.clear(); af.clear(); hf.clear(); sf.clear();
        const auto apply = [&](auto& b, auto& f) {
            return kind == 0 ? b.limit(o, f) : kind == 1 ? b.market(o, f) : b.cancel(o.id);
        };
        const bool so = apply(s, sf), mo = apply(m, mf), ao = apply(a, af), ho = apply(h, hf);
        CHECK(same(m, s, mo, so, mf, sf)); CHECK(same(a, s, ao, so, af, sf)); CHECK(same(h, s, ho, so, hf, sf));
        ++g_events; fills += (long)sf.size(); deepest = std::max(deepest, s.size());
        return g_failures == 0;
    };
    Id newest = 0;
    for (int i = 0; i < events; ++i) {
        const int u = (int)(g() % 100);
        const int kind = u < sc.limit_pct ? 0 : u < sc.limit_pct + sc.market_pct ? 1 : 2;
        // New ids are usually fresh. Cancels, and 2% of orders, pick a recent id that may be live or dead.
        const Id recent = newest - std::min<Id>(newest, g() % sc.id_range);
        const Id id = kind == 2 || g() % 50 == 0 ? recent : ++newest;
        const Qty qty = g() % 100 == 0 ? 0 : (Qty)(1 + g() % 20);       // 1% invalid
        const Side side = g() % 2 ? Side::Buy : Side::Sell;
        const std::uint64_t width = (std::uint64_t)(sc.hi - sc.lo + 1);
        Px px = sc.lo + (Px)(g() % width);
        if ((int)(g() % 100) < sc.passive_pct)
            px = side == Side::Buy ? sc.lo + (Px)(g() % (width / 2)) : sc.hi - (Px)(g() % (width / 2));
        if (!step(kind, {id, side, px, qty})) {
            std::printf("  first difference: %s, seed %llu, event %d\n", sc.name, (unsigned long long)seed, i);
            return;
        }
        // Now and then empty the book. This compares every remaining order, not only the best ones.
        if (g() % 20000 == 0 || i == events - 1)
            for (Side taker : {Side::Buy, Side::Sell}) if (!step(1, {++newest, taker, 0, 1000000000})) return;
    }
    g_fills += fills;
    std::printf("ok   %-34s seed %llu  %8ld fills, up to %zu live orders\n", sc.name, (unsigned long long)seed, fills, deepest);
}

int main(int argc, char** argv) {
    const int events = argc > 1 ? std::atoi(argv[1]) : 300000;
    const Scenario scenarios[] = {
        {"handbook mix, 41 prices",        980, 1020, 45, 15, 200, 0},
        {"6 prices, long queues",          100,  105, 45, 14, 400, 95},
        {"5000 prices, sparse book",         1, 5000, 45, 15, 200, 50},
        {"thin book, often empty",         500,  600, 35, 35,  20, 0},
    };
    const int only = argc > 2 ? std::atoi(argv[2]) : -1;
    for (int i = 0; i < (int)std::size(scenarios); ++i)
        for (std::uint64_t seed : {7, 8})
            if (only < 0 || only == i) { run_scenario(scenarios[i], events, seed); if (g_failures) return 1; }
    std::printf("%s: %ld random events, %ld fills, all books identical to the reference\n",
                g_events ? "PASS" : "NOTHING RAN", g_events, g_fills);
    return g_events == 0;
}
