// Runs every experiment and writes the tables in results/. Usage: experiments [results folder] [sessions]
//
// Reported numbers use seeds 1 to `sessions`. Strategies are tuned on a separate set of seeds.
#include "csv.hpp"
#include "exchange.hpp"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>

constexpr std::uint64_t kTestSeeds = 1, kTuningSeeds = 1000001;
constexpr double kPaperK = 1.5, kTightK = 6;              // the paper's market, and one with a spread about 4 times tighter

std::string folder = "results";
int sessions = 10000;

struct Calibration { double self = 0, cross = 0, beta_over_rate = 0, r2 = 0; };
World realistic(World w, const Calibration& c) {
    w.self = c.self; w.cross = c.cross; w.beta_over_rate = c.beta_over_rate; w.flow_r2 = c.r2;
    return w;
}
World market(double k) { World w; w.k = k; return w; }
World informed(double k, double share, double horizon = 0.1) { World w = market(k); w.informed = share; w.horizon = horizon; return w; }
const Settings kFormula{};
Settings symmetric() { Settings s; s.manage_inventory = false; return s; }

// The numbers quoted in the paper, as LaTeX commands, so that the text always matches the results.
std::ofstream numbers;
void quote_number(const std::string& name, double value, const char* format = "%.1f") {
    char text[64];
    std::snprintf(text, sizeof text, format, value);
    numbers << "\\newcommand{\\" << name << "}{" << text << "}\n";
}
void quote_interval(const std::string& name, const Interval& i, const char* format = "%.1f") {
    quote_number(name, i.value, format); quote_number(name + "Low", i.low, format); quote_number(name + "High", i.high, format);
}

// One line per strategy and world, with every measure of the handbook's list.
class Table {
public:
    explicit Table(const std::string& file) : out_(folder + "/" + file) {
        out_ << "world,strategy,mean_profit,mean_low,mean_high,sd_profit,worst_5pct,loss_probability,sd_inventory,trades,"
                "spread_earned,inventory_result,risk_adjusted,risk_adjusted_low,risk_adjusted_high,markout_0.005,markout_0.02,markout_0.05,markout_0.1,markout_0.2\n";
        std::printf("\n%-44s %-22s %8s %6s %8s %6s %7s %7s %9s\n", file.c_str(), "strategy", "mean", "sd", "worst 5%", "loss", "sd inv", "trades", "risk-adj.");
    }
    void add(const std::string& world, const std::string& strategy, const Results& r) {
        const Interval m = mean_interval(r.profit), ra = mean_interval(r.risk_adjusted());
        const double spread = mean(r.spread_earned), worst = quantile(r.profit, 0.05);
        out_ << world << ',' << strategy << ',' << m.value << ',' << m.low << ',' << m.high << ',' << stdev(r.profit) << ',' << worst << ','
             << r.loss_probability() << ',' << stdev(r.final_inventory) << ',' << mean(r.trades) << ',' << spread << ',' << m.value - spread
             << ',' << ra.value << ',' << ra.low << ',' << ra.high;
        for (double x : r.markout) out_ << ',' << x;
        out_ << '\n';
        std::printf("%-44s %-22s %8.2f %6.2f %8.1f %5.1f%% %7.2f %7.0f %9.2f\n", world.c_str(), strategy.c_str(), m.value, stdev(r.profit),
                    worst, 100 * r.loss_probability(), stdev(r.final_inventory), mean(r.trades), ra.value);
    }
private:
    std::ofstream out_;
};

// Where a falling line of (x, y) points crosses zero, by straight-line interpolation. NaN if it never does.
double zero_crossing(const std::vector<double>& x, const std::vector<double>& y) {
    for (std::size_t i = 1; i < x.size(); ++i)
        if (y[i - 1] > 0 && y[i] <= 0) return x[i - 1] + (x[i] - x[i - 1]) * y[i - 1] / (y[i - 1] - y[i]);
    return NAN;
}
// The crossing with a 95% interval, by moving the whole line up and down by its confidence band.
Interval break_even(const std::vector<double>& x, const std::vector<Results>& r) {
    std::vector<double> mid, low, high;
    for (const auto& one : r) { const Interval m = mean_interval(one.profit); mid.push_back(m.value); low.push_back(m.low); high.push_back(m.high); }
    return {zero_crossing(x, mid), zero_crossing(x, low), zero_crossing(x, high)};
}

void step3_textbook() {
    const Results s = run(market(kPaperK), symmetric(), sessions, kTestSeeds), f = run(market(kPaperK), kFormula, sessions, kTestSeeds);
    Table t("1_textbook.csv");
    t.add("textbook", "symmetric", s); t.add("textbook", "formula", f);
    const Interval ratio = stdev_ratio_interval(f.profit, s.profit);
    std::printf("the formula cuts the standard deviation of profit to %.2f of the symmetric strategy's [%.2f, %.2f]\n", ratio.value, ratio.low, ratio.high);
    std::ofstream out(folder + "/1_textbook_profits.csv");
    out << "symmetric,formula\n";
    for (std::size_t i = 0; i < s.profit.size(); ++i) out << s.profit[i] << ',' << f.profit[i] << '\n';
    quote_number("TextSymMean", mean(s.profit)); quote_number("TextSymSd", stdev(s.profit));
    quote_number("TextFormulaMean", mean(f.profit)); quote_number("TextFormulaSd", stdev(f.profit));
    quote_interval("SdRatio", ratio, "%.2f");
}

void one_assumption_at_a_time(const Calibration& c) {
    Table t("2_assumptions.csv");
    for (double k : {kPaperK, kTightK}) {
        const std::string where = k == kPaperK ? "wide: " : "tight: ";
        World clustered = realistic(market(k), c), impact = market(k);
        clustered.flow_r2 = 0;
        impact.flow_r2 = c.r2;
        const std::pair<const char*, World> worlds[] = {{"textbook", market(k)}, {"clustered orders", clustered}, {"price impact", impact},
                                                        {"both (fitted flow)", realistic(market(k), c)}, {"30% informed", informed(k, 0.3)}};
        double base = 0;
        for (const auto& [name, w] : worlds) {
            const Results f = run(w, kFormula, sessions, kTestSeeds);
            t.add(where + name, "symmetric", run(w, symmetric(), sessions, kTestSeeds)); t.add(where + name, "formula", f);
            const double m = mean(f.profit);
            if (base == 0) base = m;
            const std::string tag = std::string(k == kPaperK ? "Wide" : "Tight") +
                (name[0] == 't' ? "Text" : name[0] == 'c' ? "Clustered" : name[0] == 'p' ? "Impact" : name[0] == 'b' ? "Real" : "Informed");
            quote_number(tag + "Mean", m); quote_number(tag + "Drop", 100 * (1 - m / base), "%.0f");
        }
    }
}

// Order flow estimated separately from each day: how much do the conclusions move?
void every_day_separately(const std::vector<Row>& days, const Settings& improved) {
    Table t("3_each_day.csv");
    double low = 1e9, high = -1e9;
    for (const Row& d : days) {
        const World w = realistic(market(kTightK), {number(d, "self"), number(d, "cross"), number(d, "beta_over_rate"), number(d, "r2_flow")});
        const Results f = run(w, kFormula, sessions, kTestSeeds);
        t.add(d.at("date"), "formula", f); t.add(d.at("date"), "improved", run(w, improved, sessions, kTestSeeds));
        low = std::min(low, mean(f.profit)); high = std::max(high, mean(f.profit));
    }
    quote_number("DayLow", low); quote_number("DayHigh", high);
}

// How tight can the spread get before the formula loses money? The x-axis is the formula's half-spread at
// the close, measured in typical price moves per order: sigma / sqrt(orders per session).
void spread_sweep(const Calibration& c, const Settings& improved) {
    std::ofstream out(folder + "/4_spread_sweep.csv");
    out << "k,half_spread_in_moves,world,strategy,mean_profit,low,high\n";
    std::vector<double> xs;
    std::vector<Results> real;
    std::printf("\n4_spread_sweep.csv   mean profit\n%6s %10s %10s %10s %10s\n", "k", "spread", "textbook", "fitted flow", "improved");
    for (double k : {1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 10.0, 12.0, 16.0, 20.0, 24.0}) {
        const World plain = market(k), flow = realistic(plain, c);
        const double x = as_spread(kFormula.gamma, plain.sigma, k, 0) / 2 / (plain.sigma / std::sqrt(2 * plain.arrivals));
        const Results a = run(plain, kFormula, sessions, kTestSeeds), b = run(flow, kFormula, sessions, kTestSeeds), i = run(flow, improved, sessions, kTestSeeds);
        for (const auto& [world, strategy, r] : {std::tuple{"textbook", "formula", &a}, {"fitted flow", "formula", &b}, {"fitted flow", "improved", &i}}) {
            const Interval m = mean_interval(r->profit);
            out << k << ',' << x << ',' << world << ',' << strategy << ',' << m.value << ',' << m.low << ',' << m.high << '\n';
        }
        std::printf("%6.1f %10.2f %10.2f %10.2f %10.2f\n", k, x, mean(a.profit), mean(b.profit), mean(i.profit));
        xs.push_back(x); real.push_back(b);
        if (k == 1.5) quote_number("PaperSpreadInMoves", x);
        if (k == kTightK) quote_number("TightSpreadInMoves", x);
        if (k == 12.0) { quote_interval("VeryTightFormula", mean_interval(b.profit), "%.2f"); quote_interval("VeryTightImproved", mean_interval(i.profit), "%.2f"); }
    }
    const Interval b = break_even(xs, real);
    std::printf("with fitted flow the formula breaks even at a half-spread of %.2f moves [%.2f, %.2f]\n", b.value, b.high, b.low);
    quote_interval("SpreadBreakEven", {b.value, b.high, b.low}, "%.2f");
}

void informed_sweep(const Settings& improved) {
    std::ofstream out(folder + "/5_informed.csv");
    out << "horizon,informed_share,strategy,mean_profit,low,high,markout_0.02,markout_0.1\n";
    std::printf("\n5_informed.csv   informed share at which profit reaches zero, tight market\n");
    const std::pair<const char*, Settings> strategies[] = {{"symmetric", symmetric()}, {"formula", kFormula}, {"improved", improved}};
    for (double horizon : {0.05, 0.1, 0.2})
        for (const auto& [name, s] : strategies) {
            std::vector<double> xs;
            std::vector<Results> all;
            for (int percent = 0; percent <= 80; percent += 5) {
                const Results r = run(informed(kTightK, percent / 100.0, horizon), s, sessions / 2, kTestSeeds);
                const Interval m = mean_interval(r.profit);
                out << horizon << ',' << percent << ',' << name << ',' << m.value << ',' << m.low << ',' << m.high << ',' << r.markout[1] << ',' << r.markout[3] << '\n';
                xs.push_back(percent); all.push_back(r);
            }
            const Interval b = break_even(xs, all);
            std::printf("  they see %.0f%% of a session ahead: %-10s %.1f%% [%.1f, %.1f]\n", 100 * horizon, name, b.value, b.low, b.high);
            const std::string tag = horizon == 0.05 ? "Short" : horizon == 0.1 ? "" : "Long";
            quote_interval(std::string(name[0] == 's' ? "Symmetric" : name[0] == 'f' ? "Formula" : "Improved") + "BreakEven" + tag, b, "%.0f");
        }
}

// Step 6. Each improvement alone, then the ones that help together. All choices are made on tuning seeds.
Settings improve(const Calibration& c) {
    struct Change { std::string name; std::vector<Settings> options; Settings (*merge)(Settings, const Settings&); };
    std::vector<Change> changes{
        {"widen by estimated impact", {}, [](Settings a, const Settings& b) { a.widen = b.widen; a.markout_delay = b.markout_delay; return a; }},
        {"lean with the flow", {}, [](Settings a, const Settings& b) { a.lean = b.lean; a.memory = b.memory; return a; }},
        {"pause in bursts", {}, [](Settings a, const Settings& b) { a.burst = b.burst; a.memory = b.memory; return a; }},
        {"cap inventory", {}, [](Settings a, const Settings& b) { a.max_inventory = b.max_inventory; return a; }}};
    for (double delay : {0.002, 0.005, 0.02}) for (double x : {0.5, 0.75, 1.0, 1.25, 1.5, 2.0}) { Settings s; s.markout_delay = delay; s.widen = x; changes[0].options.push_back(s); }
    for (double memory : {0.0001, 0.0005, 0.002, 0.01}) for (double x : {0.1, 0.25, 0.5, 1.0}) { Settings s; s.memory = memory; s.lean = x; changes[1].options.push_back(s); }
    for (double memory : {0.0001, 0.0005, 0.002, 0.01}) for (double x : {0.9, 1.5, 2.5, 4.0}) { Settings s; s.memory = memory; s.burst = x; changes[2].options.push_back(s); }
    for (double x : {2, 3, 5, 8}) { Settings s; s.max_inventory = x; changes[3].options.push_back(s); }

    const World w = realistic(market(kTightK), c);
    const auto tuning_score = [&](const Settings& s) { return mean(run(w, s, 4000, kTuningSeeds).risk_adjusted()); };
    // The best option of one change, on top of what has been adopted so far.
    const auto tune = [&](const Change& change, const Settings& base) {
        Settings best = base;
        double best_score = -INFINITY;
        for (const Settings& o : change.options) {
            const Settings s = change.merge(base, o);
            if (const double x = tuning_score(s); x > best_score) { best_score = x; best = s; }
        }
        return std::pair{best, best_score};
    };

    std::vector<std::pair<std::string, Settings>> rows;
    for (const Change& change : changes) rows.push_back({change.name, tune(change, kFormula).first});
    Settings adopted = kFormula;
    double score = tuning_score(kFormula);
    std::string list;
    for (bool found = true; found;) {                     // keep adding whichever change helps most
        found = false;
        std::size_t best_index = 0; Settings best = adopted; double best_score = score + 0.02;   // ignore tiny gains
        for (std::size_t i = 0; i < changes.size(); ++i)
            if (const auto [s, x] = tune(changes[i], adopted); x > best_score) { best_score = x; best = s; best_index = i; found = true; }
        if (found) { adopted = best; score = best_score; list += (list.empty() ? "" : " + ") + changes[best_index].name; }
    }
    rows.push_back({"improved (" + list + ")", adopted});
    std::printf("\nadopted on tuning seeds: %s  (widen %.2f, markout delay %.3f, lean %.2f, memory %.4f, burst %.1f, cap %.0f)\n",
                list.c_str(), adopted.widen, adopted.markout_delay, adopted.lean, adopted.memory, adopted.burst, adopted.max_inventory);

    // Unseen seeds, and worlds that the tuning never saw.
    std::ofstream out(folder + "/6_improvements.csv");
    out << "world,change,mean_profit,sd_profit,risk_adjusted,gain,gain_low,gain_high\n";
    const std::pair<const char*, World> worlds[] = {{"tight fitted flow (tuned here)", w}, {"wide fitted flow", realistic(market(kPaperK), c)},
                                                    {"very tight fitted flow", realistic(market(12), c)}, {"tight textbook", market(kTightK)}, {"tight 30% informed", informed(kTightK, 0.3)}};
    std::printf("6_improvements.csv   change in risk-adjusted profit against the formula, unseen seeds\n");
    for (const auto& [name, world] : worlds) {
        const Results base = run(world, kFormula, sessions, kTestSeeds);
        const auto b = base.risk_adjusted();
        out << name << ",formula," << mean(base.profit) << ',' << stdev(base.profit) << ',' << mean(b) << ",0,0,0\n";
        std::printf("  %-30s formula %.2f\n", name, mean(b));
        for (const auto& [change, s] : rows) {
            const Results r = run(world, s, sessions, kTestSeeds);
            auto d = r.risk_adjusted();
            const double level = mean(d);
            for (std::size_t i = 0; i < d.size(); ++i) d[i] -= b[i];    // same sessions, so compare them pair by pair
            const Interval gain = mean_interval(d);
            out << name << ',' << change << ',' << mean(r.profit) << ',' << stdev(r.profit) << ',' << level << ',' << gain.value << ',' << gain.low << ',' << gain.high << '\n';
            std::printf("    %-60s %+6.2f [%+.2f, %+.2f]\n", change.c_str(), gain.value, gain.low, gain.high);
            if (&world == &worlds[0].second && change.starts_with("improved")) {
                quote_number("TunedFormula", mean(b), "%.2f"); quote_number("TunedImproved", level, "%.2f"); quote_interval("TunedGain", gain, "%.2f");
                quote_number("TunedGainPercent", 100 * gain.value / mean(b), "%.0f");
            }
        }
    }
    quote_number("BestWiden", adopted.widen, "%.2f");
    return adopted;
}

void step7_exchange(const Calibration& c, const Settings& improved) {
    Table t("7_exchange.csv");
    const std::pair<const char*, Settings> strategies[] = {{"symmetric", symmetric()}, {"formula", kFormula}, {"improved", improved}};
    const int n = sessions / 2;
    for (const auto& [where, w] : {std::pair{"textbook", market(kTightK)}, {"fitted flow", realistic(market(kTightK), c)}})
        for (const auto& [name, s] : strategies) {
            const Results formula_world = run(w, s, n, kTestSeeds);
            t.add(std::string(where) + ": no book", name, formula_world);
            for (double tick : {0.01, 0.02, 0.05, 0.1}) {
                ExchangeRules rules;
                rules.tick = tick;
                const Results r = run(w, s, n, kTestSeeds, [&](const Session& a, const World& b, const Settings& d) { return run_on_exchange(a, b, d, rules); });
                char label[64];
                std::snprintf(label, sizeof label, "%s: exchange tick %.2f", where, tick);
                t.add(label, name, r);
                if (tick == 0.02) {
                    const std::string tag = std::string("Exchange") + (where[0] == 't' ? "Text" : "Real") + (name[0] == 's' ? "Symmetric" : name[0] == 'f' ? "Formula" : "Improved");
                    quote_interval(tag, mean_interval(r.profit), "%.2f");
                    quote_number(tag + "NoBook", mean(formula_world.profit), "%.2f");
                    quote_number(tag + "TradesLost", 100 * (1 - mean(r.trades) / mean(formula_world.trades)), "%.0f");
                }
            }
        }
}

int main(int argc, char** argv) {
    if (argc > 1) folder = argv[1];
    if (argc > 2) sessions = std::max(100, std::atoi(argv[2]));
    numbers.open(folder + "/numbers.tex");
    quote_number("Sessions", sessions, "%.0f");

    const auto days = read_csv(folder + "/calibration.csv");
    Calibration c;                                        // the average of the days
    for (const Row& d : days) {
        const double share = 1 / (double)days.size();
        c.self += share * number(d, "self"); c.cross += share * number(d, "cross");
        c.beta_over_rate += share * number(d, "beta_over_rate"); c.r2 += share * number(d, "r2_flow");
    }
    std::printf("calibration, average of %zu days: self %.3f, cross %.3f, beta/rate %.1f, R2 %.3f\n", days.size(), c.self, c.cross, c.beta_over_rate, c.r2);
    quote_number("Branching", c.self + c.cross, "%.2f"); quote_number("SelfExcite", c.self, "%.2f"); quote_number("CrossExcite", c.cross, "%.2f"); quote_number("FlowRTwo", c.r2, "%.2f");

    double low = INFINITY, high = 0, gain_low = INFINITY, gain_high = 0, move = 0, ks_low = 1, ks_high = 0;
    for (const Row& d : days) {
        low = std::min(low, number(d, "r2_flow")); high = std::max(high, number(d, "r2_flow"));
        gain_low = std::min(gain_low, number(d, "gain_per_event")); gain_high = std::max(gain_high, number(d, "gain_per_event"));
        ks_low = std::min(ks_low, number(d, "ks_hawkes")); ks_high = std::max(ks_high, number(d, "ks_hawkes"));
        move += number(d, "move_per_order") / (double)days.size();
    }
    quote_number("FlowRTwoLow", low, "%.2f"); quote_number("FlowRTwoHigh", high, "%.2f"); quote_number("DollarMovePerOrder", move, "%.2f");
    quote_number("HawkesGainLow", gain_low, "%.2f"); quote_number("HawkesGainHigh", gain_high, "%.2f");
    quote_number("KsLow", ks_low, "%.2f"); quote_number("KsHigh", ks_high, "%.2f");

    step3_textbook();
    one_assumption_at_a_time(c);
    const Settings improved = improve(c);
    every_day_separately(days, improved);
    spread_sweep(c, improved);
    informed_sweep(improved);
    step7_exchange(c, improved);
}
