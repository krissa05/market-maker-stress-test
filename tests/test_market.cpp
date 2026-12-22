// The simulated market, the strategies, and the link to the exchange.
#include "check.hpp"
#include "exchange.hpp"

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

World real_flow() { World w; w.self = 0.44; w.cross = 0.01; w.flow_r2 = 0.5; w.k = 6; return w; }

void formula_matches_the_worked_example() {               // s = 100, sigma = 2, gamma = 0.1, k = 1.5, time left 1, q = 3
    const double r = 100 + as_shift(3, 0.1, 2, 1), spread = as_spread(0.1, 2, 1.5, 1);
    CHECK(near(r, 98.80, 1e-9) && near(spread, 1.69, 0.005));
    CHECK(near(r - spread / 2, 97.95, 0.01) && near(r + spread / 2, 99.65, 0.01));
    const Quote q = Strategy(Settings{}, World{}).quote(0, 3);
    CHECK(near(100 - q.bid_distance, 97.95, 0.01) && near(100 + q.ask_distance, 99.65, 0.01));
}
void symmetric_strategy_ignores_inventory() {
    Settings s; s.manage_inventory = false;
    const Quote q = Strategy(s, World{}).quote(0.3, 7);
    CHECK(near(q.bid_distance, q.ask_distance, 1e-12));
}
void improvements_do_what_they_say() {
    const World w;
    const auto after_three_buys = [&](Settings s) {       // buys at 0, 0.001, 0.002; the price then rises by 0.5
        s.memory = 1; s.markout_delay = 0.01;
        Strategy x(s, w);
        for (int i = 0; i < 3; ++i) x.on_market_order(0.001 * i, 1, 100);
        x.on_market_order(0.02, -1, 100.5);
        return x;
    };
    CHECK(near(after_three_buys({}).adverse_move(), 0.5, 1e-9));
    const Quote plain = after_three_buys({}).quote(0.02, 0);
    Settings s; s.widen = 2;
    CHECK(near(after_three_buys(s).quote(0.02, 0).ask_distance, plain.ask_distance + 1, 1e-9));
    s = {}; s.lean = 1;                                   // pressure is up, so both quotes move up
    CHECK(after_three_buys(s).quote(0.02, 0).ask_distance > plain.ask_distance);
    CHECK(after_three_buys(s).quote(0.02, 0).bid_distance < plain.bid_distance);
    s = {}; s.burst = 1.5;
    CHECK(after_three_buys(s).quote(0.02, 0).ask_distance == kNoQuote && after_three_buys(s).quote(0.02, 0).bid_distance < 10);
    s = {}; s.max_inventory = 2;
    CHECK(after_three_buys(s).quote(0.02, 2).bid_distance == kNoQuote && after_three_buys(s).quote(0.02, -2).ask_distance == kNoQuote);
}
void a_session_depends_only_on_its_seed() {
    const Session a = make_session(real_flow(), 5), b = make_session(real_flow(), 5), c = make_session(real_flow(), 6);
    CHECK(a.end_price == b.end_price && a.arrivals.size() == b.arrivals.size() && a.end_price != c.end_price);
}
void impact_and_clustering_keep_total_volatility() {
    for (World w : {World{}, real_flow()}) {
        std::vector<double> moves;
        for (std::uint64_t seed = 1; seed <= 6000; ++seed) moves.push_back(make_session(w, seed).end_price - w.start_price);
        CHECK(near(stdev(moves), w.sigma, 0.1) && near(mean(moves), 0, 0.1));
    }
}
void informed_traders_are_right_about_the_future() {
    World w; w.informed = 0.5;
    const Session s = make_session(w, 1);
    int informed = 0, right = 0;
    for (const Arrival& a : s.arrivals) {
        if (!a.informed || a.t + w.horizon >= w.length) continue;
        double later = s.end_price;
        for (const Arrival& b : s.arrivals) if (b.t >= a.t + w.horizon) { later = b.mid_before; break; }
        ++informed;
        right += near(a.side * (later - a.mid_before), a.reach, 1e-9);
    }
    CHECK(informed > 100 && right == informed);
}
void profit_adds_up() {
    Session s; s.arrivals = {{0.1, -1, 1, 100, 100, false}, {0.5, 1, 1, 101, 101, false}}; s.end_price = 103;
    // Buy at 99.5, buy at 100, sell one at 101.5. One left, worth 103.  Profit = -99.5 - 100 + 101.5 + 103 = 5
    const SessionResult r = score({{0.1, 1, 99.5, 100}, {0.1, 1, 100, 100}, {0.5, -1, 101.5, 101}}, s, World{});
    CHECK(near(r.profit, 5, 1e-9) && near(r.spread_earned, 1, 1e-9) && r.final_inventory == 1 && r.max_inventory == 2);
    CHECK(near(r.markout[0], (0.5 + 0 + 0.5) / 1, 1e-9));   // the price has not moved 0.005 later
}
void textbook_result_is_reproduced() {
    Settings symmetric; symmetric.manage_inventory = false;
    const Results a = run(World{}, Settings{}, 1000, 1), b = run(World{}, symmetric, 1000, 1);
    CHECK(near(stdev(a.profit) / stdev(b.profit), 0.5, 0.06) && mean(a.profit) < mean(b.profit));
}
void exchange_approaches_the_formula_as_ticks_shrink() {
    World w; w.k = 6;
    const auto gap = [&](double tick) {
        ExchangeRules rules; rules.tick = tick;
        const Results a = run(w, Settings{}, 60, 1), b = run(w, Settings{}, 60, 1, [&](const Session& s, const World& x, const Settings& y) {
            return run_on_exchange(s, x, y, rules); });
        return std::abs(mean(b.profit) / mean(a.profit) - 1);
    };
    const double fine = gap(0.01), coarse = gap(0.1);
    CHECK(fine < 0.05 && coarse > 0.15);
}
void our_order_waits_its_turn_in_the_queue() {
    // Constant price, one seller at a time. We join the back of a five-deep queue at the best bid.
    World w; w.k = 1000;                                  // the tightest possible quotes, so ours is one tick from the mid
    Settings s; s.manage_inventory = false; s.gamma = 1e-9;
    ExchangeRules rules; rules.churn = 0;
    const auto trades_after = [&](double reach) {
        Session x; x.end_price = 100.01; x.arrivals = {{0.5, -1, reach, 100.01, 100.01, false}};
        std::vector<Trade> t; run_on_exchange(x, w, s, rules, &t); return t.size();
    };
    CHECK(trades_after(rules.tick) == 0);                 // five units: exactly the makers ahead of us
    CHECK(trades_after(rules.tick * 1.2) == 1);           // the sixth unit is ours
}
int main() {
#define T(t) run(#t, t)
    T(formula_matches_the_worked_example); T(symmetric_strategy_ignores_inventory); T(improvements_do_what_they_say);
    T(a_session_depends_only_on_its_seed); T(impact_and_clustering_keep_total_volatility); T(informed_traders_are_right_about_the_future);
    T(profit_adds_up); T(textbook_result_is_reproduced); T(exchange_approaches_the_formula_as_ticks_shrink);
    T(our_order_waits_its_turn_in_the_queue);
    return g_failures != 0;
}
