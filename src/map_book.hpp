// Baseline order book: a sorted map of price levels, each a linked list of orders.
#pragma once
#include "types.hpp"
#include <algorithm>
#include <functional>
#include <list>
#include <map>
#include <unordered_map>
#include <vector>

class MapBook {
    using Level = std::list<Order>;                       // front = oldest = first to fill
    struct Where { Side side; Px px; Level::iterator it; };
    std::map<Px, Level, std::greater<Px>> bids_;          // begin() = highest bid
    std::map<Px, Level> asks_;                            // begin() = lowest ask
    std::unordered_map<Id, Where> where_;                 // O(1) cancel

    template <class Opp, class Crosses>
    void match(Order& o, Opp& opp, Crosses crosses, std::vector<Fill>& out) {
        while (o.qty > 0 && !opp.empty() && crosses(opp.begin()->first)) {
            auto lvl = opp.begin();
            Order& m = lvl->second.front();
            const Qty q = std::min(o.qty, m.qty);
            out.push_back({m.id, o.id, lvl->first, q});   // trade at the MAKER's price
            o.qty -= q; m.qty -= q;
            if (m.qty == 0) { where_.erase(m.id); lvl->second.pop_front(); }
            if (lvl->second.empty()) opp.erase(lvl);
        }
    }
    template <class M> void rest(const Order& o, M& side) {
        auto& lvl = side[o.px];
        lvl.push_back(o);
        where_[o.id] = {o.side, o.px, std::prev(lvl.end())};
    }
    template <class M> void drop(M& side, const Where& w) {
        auto lvl = side.find(w.px);
        lvl->second.erase(w.it);
        if (lvl->second.empty()) side.erase(lvl);
    }
public:
    // Returns false if rejected. Fills are appended to out; any remainder rests.
    bool limit(Order o, std::vector<Fill>& out) {
        if (o.qty <= 0 || o.px <= 0 || where_.count(o.id)) return false;
        if (o.side == Side::Buy) match(o, asks_, [&](Px p) { return p <= o.px; }, out);
        else                     match(o, bids_, [&](Px p) { return p >= o.px; }, out);
        if (o.qty > 0) { if (o.side == Side::Buy) rest(o, bids_); else rest(o, asks_); }
        return true;
    }
    bool market(Order o, std::vector<Fill>& out) {        // remainder is discarded
        if (o.qty <= 0 || where_.count(o.id)) return false;
        if (o.side == Side::Buy) match(o, asks_, [](Px) { return true; }, out);
        else                     match(o, bids_, [](Px) { return true; }, out);
        return true;
    }
    bool cancel(Id id) {
        auto f = where_.find(id);
        if (f == where_.end()) return false;
        if (f->second.side == Side::Buy) drop(bids_, f->second); else drop(asks_, f->second);
        where_.erase(f);
        return true;
    }
    Px best_bid() const { return bids_.empty() ? 0 : bids_.begin()->first; }
    Px best_ask() const { return asks_.empty() ? 0 : asks_.begin()->first; }
    std::size_t size() const { return where_.size(); }
};
