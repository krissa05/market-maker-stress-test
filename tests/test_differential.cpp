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
    int find(Id id) const { for (int i = 0; i < (int)v_.size(); ++i) if (v_[i].id == id) return i; return -1; }
    bool crosses(const Order& m, const Order& o) const {
        return m.side != o.side && (o.side == Side::Buy ? m.px <= o.px : m.px >= o.px);
    }
    void match(Order& o, bool any_price, std::vector<Fill>& out) {
        while (o.qty > 0) {
            int best = -1;
            for (int i = 0; i < (int)v_.size(); ++i) {
                if (v_[i].side == o.side || (!any_price && !crosses(v_[i], o))) continue;
                const bool buy = o.side == Side::Buy;
                if (best < 0 || (buy ? v_[i].px < v_[best].px : v_[i].px > v_[best].px)) best = i;
            }
            if (best < 0) return;
            if (o.owner != 0 && v_[best].owner == o.owner) {             // self-trade prevention
                out.push_back({v_[best].id, o.id, v_[best].px, 0});
                v_.erase(v_.begin() + best);
                continue;
            }
            const Qty q = std::min(o.qty, v_[best].qty);
            out.push_back({v_[best].id, o.id, v_[best].px, q});
            o.qty -= q;
            if ((v_[best].qty -= q) == 0) v_.erase(v_.begin() + best);
        }
    }
public:
    bool limit(Order o, std::vector<Fill>& out) { return submit(o, Tif::Gtc, out); }
    bool submit(Order o, Tif tif, std::vector<Fill>& out) {
        if (o.qty <= 0 || o.px <= 0 || find(o.id) >= 0) return false;
        Qty could = 0;
        bool cross = false;
        for (const Order& m : v_) if (crosses(m, o)) { cross = true; if (o.owner == 0 || m.owner != o.owner) could += m.qty; }
        if (tif == Tif::PostOnly && cross) return false;
        if (tif == Tif::Fok && could < o.qty) return false;
        match(o, false, out);
        if (o.qty > 0 && (tif == Tif::Gtc || tif == Tif::PostOnly)) v_.push_back(o);
        return true;
    }
    bool market(Order o, std::vector<Fill>& out) {
        if (o.qty <= 0 || find(o.id) >= 0) return false;
        match(o, true, out);
        return true;
    }
    bool modify(Id id, Px px, Qty qty, std::vector<Fill>& out) {
        const int i = find(id);
        if (i < 0 || qty <= 0 || px <= 0) return false;
        if (v_[i].px == px && qty <= v_[i].qty) { v_[i].qty = qty; return true; }
        Order o = v_[i];
        v_.erase(v_.begin() + i);
        o.px = px; o.qty = qty;
        return submit(o, Tif::Gtc, out);
    }
    bool cancel(Id id) {
        const int i = find(id);
        if (i < 0) return false;
        v_.erase(v_.begin() + i);
        return true;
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
// A fifth of the limit orders are IOC, FOK or post-only, and a fifth of the cancels are modifies instead.
// A third of all orders come from one of three owners, so self-trade prevention is exercised.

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
    std::size_t deepest = 0; long fills = 0, prevented = 0, rejected_fok = 0, rejected_post = 0, modified = 0;
    // kind: 0 limit with time in force tif, 1 market, 2 cancel, 3 modify
    const auto step = [&](int kind, const Order& o, Tif tif = Tif::Gtc) {
        mf.clear(); af.clear(); hf.clear(); sf.clear();
        const auto apply = [&](auto& b, auto& f) {
            return kind == 0 ? b.submit(o, tif, f) : kind == 1 ? b.market(o, f) : kind == 2 ? b.cancel(o.id)
                                                                                 : b.modify(o.id, o.px, o.qty, f);
        };
        const bool so = apply(s, sf), mo = apply(m, mf), ao = apply(a, af), ho = apply(h, hf);
        for (const Fill& x : sf) prevented += x.qty == 0;
        rejected_fok += kind == 0 && tif == Tif::Fok && !so && o.qty > 0;
        rejected_post += kind == 0 && tif == Tif::PostOnly && !so && o.qty > 0;
        modified += kind == 3 && so;
        CHECK(same(m, s, mo, so, mf, sf)); CHECK(same(a, s, ao, so, af, sf)); CHECK(same(h, s, ho, so, hf, sf));
        ++g_events; fills += (long)sf.size(); deepest = std::max(deepest, s.size());
        return g_failures == 0;
    };
    Id newest = 0;
    for (int i = 0; i < events; ++i) {
        const int u = (int)(g() % 100);
        int kind = u < sc.limit_pct ? 0 : u < sc.limit_pct + sc.market_pct ? 1 : 2;
        if (kind == 2 && g() % 5 == 0) kind = 3;
        const int t = (int)(g() % 15);
        const Tif tif = kind != 0 || t >= 3 ? Tif::Gtc : t == 0 ? Tif::Ioc : t == 1 ? Tif::Fok : Tif::PostOnly;
        // New ids are usually fresh. Cancels, modifies and 2% of orders pick a recent id that may be live or dead.
        const Id recent = newest - std::min<Id>(newest, g() % sc.id_range);
        const Id id = kind >= 2 || g() % 50 == 0 ? recent : ++newest;
        const Owner owner = g() % 3 == 0 ? (Owner)(1 + g() % 3) : 0;
        const Qty qty = g() % 100 == 0 ? 0 : (Qty)(1 + g() % 20);       // 1% invalid
        const Side side = g() % 2 ? Side::Buy : Side::Sell;
        const std::uint64_t width = (std::uint64_t)(sc.hi - sc.lo + 1);
        Px px = sc.lo + (Px)(g() % width);
        if ((int)(g() % 100) < sc.passive_pct)
            px = side == Side::Buy ? sc.lo + (Px)(g() % (width / 2)) : sc.hi - (Px)(g() % (width / 2));
        if (!step(kind, {id, side, px, qty, owner}, tif)) {
            std::printf("  first difference: %s, seed %llu, event %d\n", sc.name, (unsigned long long)seed, i);
            return;
        }
        // Now and then empty the book. This compares every remaining order, not only the best ones.
        if (g() % 20000 == 0 || i == events - 1)
            for (Side taker : {Side::Buy, Side::Sell}) if (!step(1, {++newest, taker, 0, 1000000000})) return;
    }
    g_fills += fills;
    std::printf("ok   %-26s seed %llu %7ld fills, %5ld self-trades prevented, %5ld FOK and %5ld post-only rejected, "
                "%6ld modified, up to %zu live\n", sc.name, (unsigned long long)seed, fills, prevented, rejected_fok,
                rejected_post, modified, deepest);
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
