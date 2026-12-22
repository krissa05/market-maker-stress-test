// The real-data replay: reading trades, inferring the touch, the fill rules, latency, and markout signs.
#include "check.hpp"
#include "random.hpp"
#include "replay.hpp"
#include <sstream>

void prices_are_read_exactly() {
    CHECK(parse_cents("104523.45000000") == 10452345);
    CHECK(parse_cents("5.1") == 510 && parse_cents("7") == 700 && parse_cents("0.01") == 1);
}
void lines_of_one_order_are_merged() {
    std::istringstream in(
        "agg_trade_id,price,quantity,first_trade_id,last_trade_id,transact_time,is_buyer_maker,is_best_match\n"
        "1,100.00,0.5,1,1,1000000,True,True\n"       // a seller hits the bid at 100.00 ...
        "2,99.99,0.25,2,2,1000400,True,True\n"       // ... and walks to 99.99 in the same millisecond
        "3,100.00,1.0,3,3,1000700,False,True\n"      // a buyer, same millisecond: a different order
        "4,100.01,2.0,4,4,1002000,False,True\n");    // a buyer, a later millisecond
    const auto o = read_real_orders(in);
    CHECK(o.size() == 3);
    CHECK(o[0].side == -1 && o[0].first == 10000 && o[0].last == 9999 && std::abs(o[0].qty - 0.75) < 1e-12);
    CHECK(o[1].side == 1 && o[1].first == 10000 && o[2].first == 10001 && o[2].us == 1002000);
}
void touch_follows_the_trades() {
    InferredTouch t(1);
    t.update({0, -1, 10000, 10000, 1});
    CHECK(!t.known());
    t.update({0, 1, 10002, 10002, 1});
    CHECK(t.known() && t.bid() == 10000 && t.ask() == 10002 && t.mid() == 100.01);
    t.update({0, 1, 9999, 9998, 1});                    // a buyer far below the old bid: the bid must give way
    CHECK(t.ask() == 9998 && t.bid() == 9997);
}

// A small day by hand: the touch is 100.00 / 100.01 and we join it, with no delay.
std::vector<RealOrder> hand_day(long long seller_last) {
    std::vector<RealOrder> d;
    for (int i = 0; i < 5; ++i) { d.push_back({i * 10, -1, 10000, 10000, 1}); d.push_back({i * 10 + 5, 1, 10001, 10001, 1}); }
    d.push_back({100, -1, 10000, seller_last, 1});      // the order that may reach our bid at 100.00
    return d;
}
HourResult run_hand(long long seller_last, bool on_touch, long long latency) {
    const auto d = hand_day(seller_last);
    ReplayOptions o; o.join_touch = true; o.fill_on_touch = on_touch; o.latency_us = latency; o.unit = 1;
    Calibration c{1, 1, 100};
    return replay_hour(d, 0, d.size(), c, Settings{}, o);
}
void through_rule_needs_a_worse_price() {
    // Every order trades exactly at the touch, where we wait, except perhaps the last seller.
    CHECK(run_hand(10000, false, 0).fills == 0);        // at our price: maybe not our turn, so never counted
    CHECK(run_hand(9999, false, 0).fills == 1);         // below it: our bid was certainly taken
    CHECK(run_hand(10000, true, 0).fills >= 8);         // the touch rule counts every order once we quote
}
void latency_delays_the_quote() {
    // With a delay longer than the gap between orders, the quote decided after order 9 is not live yet.
    CHECK(run_hand(9999, false, 0).fills == 1);
    CHECK(run_hand(9999, false, 200).fills == 0);
}
void a_filled_side_is_gone_until_requoted() {
    std::vector<RealOrder> d = hand_day(9999);
    d.push_back({101, -1, 9999, 9990, 1});              // 1 us later: our replacement bid has not arrived
    ReplayOptions o; o.join_touch = true; o.latency_us = 50; o.unit = 1;
    const HourResult r = replay_hour(d, 0, d.size(), Calibration{1, 1, 100}, Settings{}, o);
    CHECK(r.fills == 1);                                // only the bid that was live before order 10 filled
}

// A synthetic market: the mid follows a random walk and orders reach Exponential(k) cents past it.
// With impact, the mid also moves one way after each order, which is adverse selection for anyone who traded.
std::vector<RealOrder> synthetic_day(double impact_cents, std::uint64_t seed) {
    Random rng(seed);
    std::vector<RealOrder> d;
    double mid = 1000000;                               // cents
    for (long long us = 0; us < 2 * 3600000000LL; us += 1 + (long long)rng.exponential(1.0 / 20000)) {
        mid += 3 * rng.normal();
        const int side = rng.uniform() < 0.5 ? 1 : -1;
        const long long touch = side > 0 ? (long long)std::ceil(mid + 0.5) : (long long)std::floor(mid - 0.5);
        const long long last = touch + side * (long long)rng.exponential(0.5);
        d.push_back({us, side, touch, last, 0.01});
        mid += side * impact_cents;
    }
    return d;
}
void markouts_see_adverse_selection() {
    Settings s; s.gamma = 1e-4;
    ReplayOptions o; o.latency_us = 0;
    const auto pick = [&](double impact) {
        const auto day = synthetic_day(impact, 3);
        HourResult total;
        for (const HourResult& h : replay_day(day, s, o)) {
            total.fills += h.fills; total.spread_earned += h.spread_earned; total.markout[1] += h.markout[1];
        }
        return total;
    };
    const HourResult calm = pick(0), toxic = pick(2);
    // Per bitcoin traded: spread earned, and the markout (spread earned plus the later move of the mid).
    const auto per = [&](const HourResult& r, double x) { return x / (r.fills * o.unit); };
    std::printf("  calm: %.0f fills, spread %.4f, markout %.4f   toxic: %.0f fills, spread %.4f, markout %.4f\n",
                calm.fills, per(calm, calm.spread_earned), per(calm, calm.markout[1]),
                toxic.fills, per(toxic, toxic.spread_earned), per(toxic, toxic.markout[1]));
    CHECK(calm.fills > 100 && toxic.fills > 100);
    CHECK(calm.spread_earned > 0 && toxic.spread_earned > 0);
    // Even with no impact, a quote at a one-tick touch fills under the "through" rule only when an order sweeps
    // past it, and the sweep moves the touch: some loss after fills is built in. Impact adds 2 cents per order.
    const double lost_calm = per(calm, calm.spread_earned) - per(calm, calm.markout[1]);
    const double lost_toxic = per(toxic, toxic.spread_earned) - per(toxic, toxic.markout[1]);
    CHECK(lost_toxic > lost_calm + 0.015 && lost_toxic < lost_calm + 0.05);
}
void calibration_recovers_the_reach() {
    const auto day = synthetic_day(0, 5);
    const Calibration c = calibrate(std::span<const RealOrder>(day).first(day.size() / 2), 1);
    // Reach past the mid: half a tick to the touch, plus Exponential(0.5) whole cents, in dollars: about 0.025.
    CHECK(c.k > 25 && c.k < 60 && c.sigma > 0 && c.orders > 1000);
}

int main() {
    run("prices_are_read_exactly", prices_are_read_exactly);
    run("lines_of_one_order_are_merged", lines_of_one_order_are_merged);
    run("touch_follows_the_trades", touch_follows_the_trades);
    run("through_rule_needs_a_worse_price", through_rule_needs_a_worse_price);
    run("latency_delays_the_quote", latency_delays_the_quote);
    run("a_filled_side_is_gone_until_requoted", a_filled_side_is_gone_until_requoted);
    run("markouts_see_adverse_selection", markouts_see_adverse_selection);
    run("calibration_recovers_the_reach", calibration_recovers_the_reach);
    if (g_failures) std::printf("%d checks failed\n", g_failures); else std::printf("all passed\n");
    return g_failures != 0;
}
