// Replays real Binance trades against a strategy's quotes, at the real tick of one cent.
//
// The public archive has every trade but not the order book, so the book is inferred from the trades: a seller
// who traded at price p hit the best bid, so the bid was p; a buyer marks the ask the same way. A quote fills
// when a real market order would have reached it:
//   - "through" (the main rule): the order traded at a worse price than our quote, so it took every order at
//     our price, ours included. This never counts a fill that could not have happened.
//   - "touch": the order traded at our price. This ignores the queue ahead of us, so it counts some fills that
//     would not have happened. The truth lies between the two.
// Quotes reach the exchange `latency` after the strategy decides them, and a quote that has filled is gone
// until the next one arrives. Our orders are assumed too small to change what other traders did.
#pragma once
#include "strategy.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <istream>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

// One market order, rebuilt from the aggTrades lines it produced: lines on the same side in the same
// millisecond are one order that walked through several price levels.
struct RealOrder {
    long long us;                                         // time, microseconds since 1970
    int side;                                             // +1 a buyer, who takes asks; -1 a seller
    long long first, last;                                // prices of its first and last trade, in cents
    double qty;                                           // bitcoin
};

// "104523.45000000" -> 10452345. Exact, unlike going through a double.
inline long long parse_cents(const char* s) {
    char* end = nullptr;
    long long whole = std::strtoll(s, &end, 10), cents = 0;
    if (end == s) throw std::runtime_error(std::string("not a price: ") + s);
    if (*end == '.') {
        for (int i = 0; i < 2; ++i) cents = cents * 10 + (std::isdigit((unsigned char)end[1 + i]) ? end[1 + i] - '0' : 0);
        if (!std::isdigit((unsigned char)end[1])) cents = 0;
    }
    return whole * 100 + cents;
}

// Adds one line of aggTrades (trade id, price, quantity, first id, last id, time in us, buyer was maker,
// best match) to a day. The line is modified in place.
inline void add_trade_line(std::vector<RealOrder>& out, char* line) {
    if (!*line || std::isalpha((unsigned char)line[0])) return;            // a header, if the file has one
    const char* f[8];
    int n = 0;
    f[n++] = line;
    for (char* c = line; *c && n < 8; ++c) if (*c == ',') { *c = '\0'; f[n++] = c + 1; }
    if (n < 7) throw std::runtime_error("unexpected line in trades file");
    const long long px = parse_cents(f[1]), us = std::atoll(f[5]);
    const double qty = std::atof(f[2]);
    const int side = (f[6][0] == 'T' || f[6][0] == 't') ? -1 : 1;           // the buyer waited, so a seller traded
    if (!out.empty() && out.back().us / 1000 == us / 1000 && out.back().side == side) {
        out.back().last = px;
        out.back().qty += qty;
    } else {
        out.push_back({us, side, px, px, qty});
    }
}
inline std::vector<RealOrder> read_real_orders(std::istream& in) {
    std::vector<RealOrder> out;
    std::string line;
    while (std::getline(in, line)) add_trade_line(out, line.data());
    return out;
}
inline std::vector<RealOrder> read_real_orders(std::FILE* in) {
    std::vector<RealOrder> out;
    char line[512];
    while (std::fgets(line, sizeof line, in)) {
        line[std::strcspn(line, "\r\n")] = '\0';
        add_trade_line(out, line);
    }
    return out;
}

// The best bid and ask as the trades reveal them.
class InferredTouch {
public:
    explicit InferredTouch(long long tick) : tick_(tick) {}
    // An order's first trade is at the best price on its side just before it arrived: the exact touch then.
    void before(const RealOrder& o) {
        if (o.side > 0) { ask_ = o.first; if (bid_ && bid_ >= ask_) bid_ = ask_ - tick_; }
        else            { bid_ = o.first; if (ask_ && ask_ <= bid_) ask_ = bid_ + tick_; }
    }
    void update(const RealOrder& o) {
        // After walking the book, the order left the price it last traded at as the new best on that side.
        if (o.side > 0) { ask_ = o.last; if (bid_ && bid_ >= ask_) bid_ = ask_ - tick_; }
        else            { bid_ = o.last; if (ask_ && ask_ <= bid_) ask_ = bid_ + tick_; }
    }
    bool known() const { return bid_ && ask_; }
    long long bid() const { return bid_; }
    long long ask() const { return ask_; }
    double mid() const { return (double)(bid_ + ask_) / 200; }                    // dollars
private:
    long long tick_, bid_ = 0, ask_ = 0;
};

// What the formula needs, measured on an hour of trades: volatility per hour and how far orders reach.
struct Calibration { double sigma = 0, k = 0, orders = 0; };
inline Calibration calibrate(std::span<const RealOrder> hour, long long tick) {
    InferredTouch touch(tick);
    double var = 0, reach = 0, n = 0;
    for (const RealOrder& o : hour) {
        touch.before(o);
        if (touch.known()) {
            const double mid = touch.mid();
            reach += std::max(0.005, o.side * ((double)o.last / 100 - mid));
            ++n;
            touch.update(o);
            var += (touch.mid() - mid) * (touch.mid() - mid);
        } else {
            touch.update(o);
        }
    }
    if (n < 100) return {};
    return {std::sqrt(var), n / reach, n};                 // k: reach is roughly exponential with mean 1/k
}

// Steps back from one-sided flow, as market makers do to avoid trading with better-informed orders.
//   - imbalance: buyers minus sellers over the last `window_us`, in bitcoin. Above `max_imbalance` the ask
//     is pulled (buyers are pushing the price up); below minus that, the bid.
//   - sweeps: an order that walked through more than one price level pulls the side it hit for `cooldown_us`.
// The decision uses only orders already seen, and a pulled quote still takes `latency` to leave the book.
// Quotes are decided at each order, so a pulled side returns at the first order after its cooldown.
struct FlowFilter {
    long long window_us = 0;                              // 0: no imbalance rule
    double max_imbalance = 0;                             // bitcoin
    bool pull_on_sweep = false;
    long long cooldown_us = 0;
    bool on() const { return window_us > 0 || pull_on_sweep; }
};

struct ReplayOptions {
    long long tick = 1;                                   // cents
    double unit = 0.001;                                  // bitcoin per quote
    long long latency_us = 1000;                          // from deciding a quote to it being live
    bool fill_on_touch = false;
    bool join_touch = false;                              // baseline: always quote the best bid and ask
    FlowFilter filter;
};

constexpr std::array<long long, 3> kReplayMarkouts{1000000, 10000000, 60000000};   // 1 s, 10 s, 60 s

struct HourResult {
    double profit = 0;                                    // dollars, inventory valued at the last mid, before fees
    double notional = 0;                                  // dollars traded
    double spread_earned = 0;                             // dollars: distance from the mid when we traded
    double fills = 0;                                     // in quote units (a partial fill counts its share)
    double max_inventory = 0;
    std::array<double, kReplayMarkouts.size()> markout{}; // dollars: how the mid moved for us after each fill
    double net(double fee_bps) const { return profit - notional * fee_bps / 1e4; }
};

// Trades one hour, day[begin, end), with the formula calibrated on the hour before. Markouts may look past
// the end of the hour, into the rest of the day.
inline HourResult replay_hour(std::span<const RealOrder> day, std::size_t begin, std::size_t end,
                              const Calibration& cal, const Settings& settings, const ReplayOptions& opt) {
    HourResult r;
    if (begin >= end || cal.k <= 0) return r;
    constexpr double kHourUs = 3600e6;
    const long long start = day[begin].us;
    World w;                                              // only sigma, k and the length are used
    w.sigma = cal.sigma; w.k = cal.k; w.length = 1;
    Strategy strategy(settings, w);
    InferredTouch touch(opt.tick);
    for (std::size_t i = begin > 2000 ? begin - 2000 : 0; i < begin; ++i) touch.update(day[i]);   // the book before the hour

    struct Quotes { long long bid = 0, ask = 0; };        // 0 = no quote on that side
    Quotes live, pending;
    long long pending_at = -1;
    double cash = 0, inventory = 0;
    struct Fill { long long us; int side; double price, units; };
    std::vector<Fill> fills;
    std::deque<std::pair<long long, double>> flow;        // (time, signed bitcoin) inside the filter's window
    double imbalance = 0;
    long long pull_ask_until = -1, pull_bid_until = -1;

    const auto decide = [&](double t, long long now) {
        Quotes q;
        if (!touch.known()) return q;
        if (opt.join_touch) {
            q = {touch.bid(), touch.ask()};
        } else {
            const Quote d = strategy.quote(t, inventory);
            const double mid = touch.mid() * 100;         // cents
            if (std::isfinite(d.bid_distance)) q.bid = (long long)std::floor((mid - d.bid_distance * 100) / (double)opt.tick) * opt.tick;
            if (std::isfinite(d.ask_distance)) q.ask = (long long)std::ceil((mid + d.ask_distance * 100) / (double)opt.tick) * opt.tick;
            // Post-only: a quote that would cross is moved back to the touch instead of trading.
            if (q.bid) q.bid = std::min(q.bid, touch.ask() - opt.tick);
            if (q.ask) q.ask = std::max(q.ask, touch.bid() + opt.tick);
        }
        if (opt.filter.on()) {
            const FlowFilter& f = opt.filter;
            if (now < pull_ask_until || (f.window_us > 0 && imbalance > f.max_imbalance)) q.ask = 0;
            if (now < pull_bid_until || (f.window_us > 0 && imbalance < -f.max_imbalance)) q.bid = 0;
        }
        if (settings.max_inventory > 0 && inventory >= settings.max_inventory) q.bid = 0;
        if (settings.max_inventory > 0 && inventory <= -settings.max_inventory) q.ask = 0;
        return q;
    };

    for (std::size_t i = begin; i < end; ++i) {
        const RealOrder& o = day[i];
        if (pending_at >= 0 && pending_at <= o.us) { live = pending; pending_at = -1; }
        touch.before(o);
        const double mid_before = touch.known() ? touch.mid() : (double)o.first / 100;
        long long& ours = o.side > 0 ? live.ask : live.bid;          // a buyer meets our ask, a seller our bid
        if (ours) {
            const bool reached = o.side > 0 ? (opt.fill_on_touch ? o.last >= ours : o.last > ours)
                                            : (opt.fill_on_touch ? o.last <= ours : o.last < ours);
            if (reached) {
                const double units = std::min(1.0, o.qty / opt.unit), price = (double)ours / 100;
                const int we = -o.side;                   // we sell to a buyer, buy from a seller
                cash -= we * price * units * opt.unit;
                inventory += we * units;
                r.notional += price * units * opt.unit;
                r.spread_earned += we * (mid_before - price) * units * opt.unit;
                r.fills += units;
                r.max_inventory = std::max(r.max_inventory, std::abs(inventory));
                fills.push_back({o.us, we, price, units});
                ours = 0;                                 // filled: gone until the next quote arrives
            }
        }
        touch.update(o);
        if (opt.filter.window_us > 0) {
            flow.emplace_back(o.us, o.side * o.qty);
            imbalance += o.side * o.qty;
            while (!flow.empty() && flow.front().first <= o.us - opt.filter.window_us) {
                imbalance -= flow.front().second;
                flow.pop_front();
            }
        }
        if (opt.filter.pull_on_sweep && o.last != o.first)
            (o.side > 0 ? pull_ask_until : pull_bid_until) = o.us + opt.filter.cooldown_us;
        const double t = (double)(o.us - start) / kHourUs;
        strategy.on_market_order(t, o.side, mid_before);
        const Quotes next = decide(t, o.us);
        if (opt.latency_us == 0) live = next;
        else { pending = next; pending_at = o.us + opt.latency_us; }
    }
    r.profit = cash + inventory * touch.mid() * opt.unit;

    // Markouts: the mid h after each fill. Fills are in time order, so one pass per horizon.
    for (std::size_t h = 0; h < kReplayMarkouts.size(); ++h) {
        InferredTouch later(opt.tick);
        std::size_t j = begin > 2000 ? begin - 2000 : 0;
        for (const Fill& f : fills) {
            while (j < day.size() && day[j].us <= f.us + kReplayMarkouts[h]) later.update(day[j++]);
            r.markout[h] += f.side * (later.mid() - f.price) * f.units * opt.unit;
        }
    }
    return r;
}

// Splits a day into clock hours: the index of the first order of each hour, and the end.
inline std::vector<std::size_t> hour_starts(std::span<const RealOrder> day) {
    std::vector<std::size_t> out;
    long long hour = -1;
    for (std::size_t i = 0; i < day.size(); ++i)
        if (day[i].us / 3600000000LL != hour) { hour = day[i].us / 3600000000LL; out.push_back(i); }
    out.push_back(day.size());
    return out;
}

// Every hour of a day but the first, each traded with the formula calibrated on the hour before.
inline std::vector<HourResult> replay_day(std::span<const RealOrder> day, const Settings& s, const ReplayOptions& o) {
    const auto h = hour_starts(day);
    std::vector<HourResult> out;
    for (std::size_t i = 1; i + 1 < h.size(); ++i) {
        const Calibration cal = calibrate(day.subspan(h[i - 1], h[i] - h[i - 1]), o.tick);
        if (cal.k > 0) out.push_back(replay_hour(day, h[i], h[i + 1], cal, s, o));
    }
    return out;
}
