// Step 7: the same sessions, but on the real matching engine. Our quotes are orders in the book: they sit on
// whole ticks and fill only after everyone ahead of us at the same price.
//
// The formula says that an order reaches distance d with chance exp(-k d). A book gives the same rule if
// other makers offer an equal amount at every price and order sizes are exponential: an order big enough to
// eat through d of depth reaches distance d. So this world matches the formula's world as ticks get small,
// and any difference in the results comes from ticks and queues.
#pragma once
#include "array_book.hpp"
#include "simulate.hpp"
#include <vector>

struct ExchangeRules {
    double tick = 0.02;                                   // smallest price step
    int depth = 5;                                        // other makers' orders at every price, one unit each
    double band = 2.5;                                    // they quote up to this far from the mid
    int churn = 20;                                       // orders per arrival that lose their place and rejoin at the back
};

// The crowd of other makers. They follow the mid-price at once and refill what is taken.
class OtherMakers {
public:
    OtherMakers(ArrayBook<>& book, const ExchangeRules& rules, Px max_px, std::uint64_t seed)
        : book_(book), rules_(rules), queue_((std::size_t)max_px + 1), rng_(seed) {}

    // First call: leave every price that is now on the wrong side of the mid or outside the band.
    void leave(double mid) {
        const Px lowest = to_tick_up(mid - rules_.band), highest = to_tick_down(mid + rules_.band);
        for (Px p = low_; p <= high_; ++p)
            if (p < lowest || p > highest || side_at(p, mid) != side_at(p, mid_))
                for (; !queue_[p].empty(); queue_[p].pop_back()) book_.cancel(queue_[p].back());
        low_ = lowest; high_ = highest; mid_ = mid;
    }
    // Second call: fill every price up to the usual depth. New orders go to the back of the queue.
    void refill() {
        for (int i = 0; i < rules_.churn; ++i) {
            auto& q = queue_[low_ + (Px)(rng_.uniform() * (double)(high_ - low_ + 1))];
            if (q.empty()) continue;
            const auto victim = q.begin() + (std::ptrdiff_t)(rng_.uniform() * (double)q.size());
            book_.cancel(*victim);
            q.erase(victim);
        }
        for (Px p = low_; p <= high_; ++p)
            while ((int)queue_[p].size() < rules_.depth) {
                book_.limit({next_id_, side_at(p, mid_), p, 1}, no_fills_);
                queue_[p].push_back(next_id_++);
            }
    }
    void filled(Px p) { queue_[p].erase(queue_[p].begin()); }   // the oldest order at a price always fills first
    Id new_id() { return next_id_++; }

private:
    ArrayBook<>& book_;
    ExchangeRules rules_;
    std::vector<std::vector<Id>> queue_;                  // our own copy of who waits at each price, oldest first
    std::vector<Fill> no_fills_;                          // makers never cross the mid, so this stays empty
    Random rng_;
    Px low_ = 1, high_ = 0;
    double mid_ = 0;
    Id next_id_ = 1;

    Side side_at(Px p, double mid) const { return (double)p * rules_.tick < mid ? Side::Buy : Side::Sell; }
    Px to_tick_up(double x) const { return (Px)std::ceil(x / rules_.tick); }
    Px to_tick_down(double x) const { return (Px)std::floor(x / rules_.tick); }
};

// One of our two quotes. It keeps its place in the queue for as long as its price does not change.
struct OurOrder {
    Side side;
    Id id = 0;
    Px px = 0;                                            // 0 = not in the book
    void cancel(ArrayBook<>& book) { if (px) book.cancel(id); px = 0; }
};

inline SessionResult run_on_exchange(const Session& s, const World& w, const Settings& settings, const ExchangeRules& rules = {},
                                     std::vector<Trade>* trades_out = nullptr,
                                     const std::function<void(const ArrayBook<>&, const Arrival&, const OurOrder&, const OurOrder&, double)>& watch = {}) {
    const Px max_px = (Px)(2 * w.start_price / rules.tick);
    ArrayBook<> book(1, max_px, 8192);
    OtherMakers others(book, rules, max_px, 12345);
    Strategy strategy(settings, w);
    OurOrder bid{Side::Buy}, ask{Side::Sell};
    std::vector<Trade> trades;
    std::vector<Fill> fills;
    double inventory = 0;

    for (const Arrival& a : s.arrivals) {
        if (a.t >= 0) {
            // 1. Where do we want to be? Round away from the mid, and never cross it.
            const Quote q = strategy.quote(a.t, inventory);
            const double mid = a.mid_before;
            Px want_bid = 0, want_ask = 0;
            if (q.bid_distance < rules.band) want_bid = (Px)std::floor((mid - std::max(0.0, q.bid_distance)) / rules.tick);
            if (q.ask_distance < rules.band) want_ask = (Px)std::ceil((mid + std::max(0.0, q.ask_distance)) / rules.tick);
            // 2. Everyone reacts to the new mid-price: first cancels, then new orders.
            if (bid.px != want_bid) bid.cancel(book);
            if (ask.px != want_ask) ask.cancel(book);
            others.leave(mid);
            others.refill();
            const auto place = [&](OurOrder& o, Px px) {
                if (px == 0 || o.px == px) return;
                o.id = others.new_id(); o.px = px;
                fills.clear();
                book.limit({o.id, o.side, px, 1}, fills);
            };
            place(bid, want_bid);
            place(ask, want_ask);
            if (watch) watch(book, a, bid, ask, inventory);
            // 3. The market order arrives, big enough to eat through `reach` of depth.
            const Qty size = std::lround(a.reach / rules.tick * rules.depth);
            fills.clear();
            if (size > 0) book.market({others.new_id(), a.side > 0 ? Side::Buy : Side::Sell, 0, size}, fills);
            for (const Fill& f : fills) {
                OurOrder& ours = a.side > 0 ? ask : bid;
                if (ours.px && f.maker == ours.id) {
                    trades.push_back({a.t, -a.side, (double)f.px * rules.tick, mid});
                    inventory -= a.side;
                    ours.px = 0;
                } else others.filled(f.px);
            }
        }
        strategy.on_market_order(a.t, a.side, a.mid_before);
    }
    if (trades_out) *trades_out = trades;
    return score(trades, s, w);
}
