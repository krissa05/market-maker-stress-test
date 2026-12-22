// Fast order book: price levels in an array indexed by price, orders in a memory pool.
//
//   price  --(px - min_px)-->  Level {head, tail}  -->  Order <-> Order <-> Order   (oldest first)
//   id     --(hash index)--->  slot of the order in the pool, for O(1) cancel
//
// Prices must lie in a band fixed at construction. Limit orders outside it are rejected.
#pragma once
#include "flat_index.hpp"
#include "types.hpp"
#include <algorithm>
#include <bit>
#include <cassert>
#include <vector>

template <class Index = FlatIndex>
class ArrayBook {
public:
    // Room for expected_orders live orders is allocated here. The book still grows past that.
    ArrayBook(Px min_px, Px max_px, std::size_t expected_orders = 1024)
        : min_px_(min_px), max_px_(max_px),
          bids_(static_cast<std::size_t>(max_px - min_px + 1)),
          asks_(static_cast<std::size_t>(max_px - min_px + 1)), index_(expected_orders) {
        assert(0 < min_px && min_px <= max_px);
        pool_.reserve(expected_orders);
    }

    // Returns false if rejected. Fills are appended to out; any remainder rests.
    bool limit(Order o, std::vector<Fill>& out) { return submit(o, Tif::Gtc, out); }

    // A limit order with a time in force (see types.hpp). Returns false if rejected, and then nothing happened.
    bool submit(Order o, Tif tif, std::vector<Fill>& out) {
        if (o.qty <= 0 || o.px < min_px_ || o.px > max_px_ || index_.find(o.id) != kNil) return false;
        const int limit = static_cast<int>(o.px - min_px_);
        const bool buy = o.side == Side::Buy;
        if (tif == Tif::PostOnly && would_cross(buy, limit)) return false;
        if (tif == Tif::Fok && tradable(buy, limit, o.owner, o.qty) < o.qty) return false;
        if (buy) match(o, asks_, [=](int ask) { return ask <= limit; }, out);
        else     match(o, bids_, [=](int bid) { return bid >= limit; }, out);
        if (o.qty > 0 && (tif == Tif::Gtc || tif == Tif::PostOnly)) rest(o, limit);
        return true;
    }
    // Changes a waiting order to price px and remaining quantity qty. Lowering the quantity at the same price
    // keeps the order's place in the queue. Anything else (a new price or a larger quantity) is a cancel and a
    // new Gtc order with the same id, which goes to the back of the queue and may trade at once.
    bool modify(Id id, Px px, Qty qty, std::vector<Fill>& out) {
        const Slot s = index_.find(id);
        if (s == kNil || qty <= 0 || px < min_px_ || px > max_px_) return false;
        Node& n = pool_[s];
        if (min_px_ + n.level == px && qty <= n.qty) { n.qty = qty; return true; }
        const Order o{id, n.side, px, qty, n.owner};
        if (n.side == Side::Buy) remove(s, bids_); else remove(s, asks_);
        return submit(o, Tif::Gtc, out);
    }
    // Trades at any price; the remainder is discarded. o.px is ignored.
    bool market(Order o, std::vector<Fill>& out) {
        if (o.qty <= 0 || index_.find(o.id) != kNil) return false;
        if (o.side == Side::Buy) match(o, asks_, [](int) { return true; }, out);
        else                     match(o, bids_, [](int) { return true; }, out);
        return true;
    }
    bool cancel(Id id) {
        const Slot s = index_.find(id);
        if (s == kNil) return false;
        if (pool_[s].side == Side::Buy) remove(s, bids_); else remove(s, asks_);
        return true;
    }
    Px best_bid() const { return bids_.best == kNone ? 0 : min_px_ + bids_.best; }   // 0 = no bids
    Px best_ask() const { return asks_.best == kNone ? 0 : min_px_ + asks_.best; }   // 0 = no asks
    std::size_t size() const { return index_.size(); }
    // Calls visit(id, qty) for every order at one price, oldest first. For drawing and tests, not for speed.
    template <class Visit> void for_each_at(Side side, Px px, Visit visit) const {
        if (px < min_px_ || px > max_px_) return;
        const Ladder& own = side == Side::Buy ? bids_ : asks_;
        for (Slot s = own.levels[(std::size_t)(px - min_px_)].head; s != kNil; s = pool_[s].next) visit(pool_[s].id, pool_[s].qty);
    }

private:
    using Slot = std::uint32_t;                           // position in pool_; half the size of a pointer
    static constexpr Slot kNil = Index::kNil;
    static constexpr int kNone = -1;                      // "no level"

    struct Node { Id id; Qty qty; Slot prev, next; int level; Side side; Owner owner; };   // owner fits in padding
    static_assert(sizeof(Node) == 32, "two orders per 64-byte cache line");
    struct Level { Slot head = kNil, tail = kNil; };      // head = oldest = first to fill

    // One side of the book. occupied has one bit per level, so 64 levels are searched at a time.
    struct Ladder {
        std::vector<Level> levels;
        std::vector<std::uint64_t> occupied;
        int best = kNone;
        explicit Ladder(std::size_t n) : levels(n), occupied((n + 63) / 64) {}

        void mark(int l)  { occupied[l / 64] |=  (1ull << (l % 64)); }
        void clear(int l) { occupied[l / 64] &= ~(1ull << (l % 64)); }
        int lowest_from(int l) const {                    // lowest occupied level >= l
            std::size_t w = l / 64;
            std::uint64_t bits = occupied[w] & (~0ull << (l % 64));
            while (!bits) { if (++w == occupied.size()) return kNone; bits = occupied[w]; }
            return static_cast<int>(w * 64) + std::countr_zero(bits);
        }
        int highest_from(int l) const {                   // highest occupied level <= l
            std::size_t w = l / 64;
            std::uint64_t bits = occupied[w] & (~0ull >> (63 - l % 64));
            while (!bits) { if (w-- == 0) return kNone; bits = occupied[w]; }
            return static_cast<int>(w * 64) + 63 - std::countl_zero(bits);
        }
    };

    Px min_px_, max_px_;
    Ladder bids_, asks_;
    std::vector<Node> pool_;
    Slot free_ = kNil;                                    // freed slots, linked through Node::next
    Index index_;

    template <class Crosses>
    void match(Order& o, Ladder& opp, Crosses crosses, std::vector<Fill>& out) {
        while (o.qty > 0 && opp.best != kNone && crosses(opp.best)) {
            const Slot s = opp.levels[opp.best].head;     // best price, then oldest order
            Node& maker = pool_[s];
            if (o.owner != 0 && maker.owner == o.owner) {     // self-trade prevention: cancel the resting order
                out.push_back({maker.id, o.id, min_px_ + opp.best, 0});
                remove(s, opp);
                continue;
            }
            const Qty q = std::min(o.qty, maker.qty);
            out.push_back({maker.id, o.id, min_px_ + opp.best, q});   // trade at the MAKER's price
            o.qty -= q;
            maker.qty -= q;
            if (maker.qty == 0) remove(s, opp);           // also moves opp.best if the level is now empty
        }
    }
    // Would an order at this level trade on arrival?
    bool would_cross(bool buy, int limit) const {
        return buy ? asks_.best != kNone && asks_.best <= limit : bids_.best != kNone && bids_.best >= limit;
    }
    // How much an order could trade on arrival, counting at most `enough`. Orders of the same owner do not
    // count: self-trade prevention would cancel them rather than trade with them.
    Qty tradable(bool buy, int limit, Owner owner, Qty enough) const {
        const Ladder& opp = buy ? asks_ : bids_;
        const int last = static_cast<int>(opp.levels.size()) - 1;
        Qty sum = 0;
        for (int l = opp.best; l != kNone && (buy ? l <= limit : l >= limit);
             l = buy ? (l == last ? kNone : opp.lowest_from(l + 1)) : (l == 0 ? kNone : opp.highest_from(l - 1)))
            for (Slot s = opp.levels[l].head; s != kNil; s = pool_[s].next) {
                if (owner == 0 || pool_[s].owner != owner) sum += pool_[s].qty;
                if (sum >= enough) return sum;
            }
        return sum;
    }
    void rest(const Order& o, int level) {
        Ladder& own = o.side == Side::Buy ? bids_ : asks_;
        Level& lvl = own.levels[level];
        const Slot s = allocate();
        pool_[s] = {o.id, o.qty, lvl.tail, kNil, level, o.side, o.owner};
        if (lvl.tail == kNil) { lvl.head = s; own.mark(level); }
        else pool_[lvl.tail].next = s;
        lvl.tail = s;
        if (own.best == kNone || (o.side == Side::Buy ? level > own.best : level < own.best)) own.best = level;
        index_.insert(o.id, s);
    }
    // Unlink an order from its level, then free its slot. Used by both fills and cancels.
    void remove(Slot s, Ladder& own) {
        const Node n = pool_[s];
        Level& lvl = own.levels[n.level];
        if (n.prev == kNil) lvl.head = n.next; else pool_[n.prev].next = n.next;
        if (n.next == kNil) lvl.tail = n.prev; else pool_[n.next].prev = n.prev;
        if (lvl.head == kNil) {
            own.clear(n.level);
            if (n.level == own.best) own.best = n.side == Side::Buy ? own.highest_from(n.level) : own.lowest_from(n.level);
        }
        index_.erase(n.id);
        pool_[s].next = free_;
        free_ = s;
    }
    Slot allocate() {
        if (free_ == kNil) { pool_.emplace_back(); return static_cast<Slot>(pool_.size() - 1); }
        const Slot s = free_;
        free_ = pool_[s].next;
        return s;
    }
};
