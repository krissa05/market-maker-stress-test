// Draws every chart from the tables in results/. Usage: make_charts [results folder]
#include "chart.hpp"
#include "csv.hpp"
#include <filesystem>

std::string folder = "results";

std::vector<Row> where(const std::vector<Row>& rows, const std::string& column, const std::string& value) {
    std::vector<Row> out;
    for (const Row& r : rows) if (r.at(column) == value) out.push_back(r);
    return out;
}
Line line_of(const std::vector<Row>& rows, const std::string& name, const std::string& c, const std::string& x, const std::string& y,
             const std::string& low = "", const std::string& high = "") {
    Line l{name, c, {}, {}, {}, {}};
    for (const Row& r : rows) {
        l.x.push_back(number(r, x)); l.y.push_back(number(r, y));
        if (!low.empty()) { l.low.push_back(number(r, low)); l.high.push_back(number(r, high)); }
    }
    return l;
}
std::string format(const char* f, double v) { char b[64]; std::snprintf(b, sizeof b, f, v); return b; }

void spread_chart() {
    const auto rows = read_csv(folder + "/4_spread_sweep.csv");
    Chart c("The formula loses money in tight markets once orders behave like Binance orders",
            "Mean profit per simulated session", "Half-spread at the close, in typical price moves per order (tighter to the left)", "Profit");
    c.x_range(0.33, 1.45, {0.4, 0.6, 0.8, 1.0, 1.2, 1.4});
    c.y_range(-2, 14, {-2, 0, 2, 4, 6, 8, 10, 12, 14});
    c.axes();
    std::vector<Row> tight;
    for (const Row& r : rows) if (number(r, "k") >= 6) tight.push_back(r);
    const Line text = line_of(where(tight, "world", "textbook"), "Formula, textbook orders", colour::blue, "half_spread_in_moves", "mean_profit", "low", "high");
    const auto real = where(tight, "world", "fitted flow");
    const Line flow = line_of(where(real, "strategy", "formula"), "Formula, flow fitted to Binance", colour::orange, "half_spread_in_moves", "mean_profit", "low", "high");
    const Line better = line_of(where(real, "strategy", "improved"), "Improved, flow fitted to Binance", colour::aqua, "half_spread_in_moves", "mean_profit", "low", "high");
    c.legend({{text.name, text.colour}, {flow.name, flow.colour}, {better.name, better.colour}});
    for (const Line* l : {&text, &better, &flow}) { c.line(*l); for (std::size_t i = 0; i < l->x.size(); ++i) c.dot(l->x[i], l->y[i], l->colour); }
    for (std::size_t i = 1; i < flow.x.size(); ++i)
        if (flow.y[i - 1] > 0 && flow.y[i] <= 0) {
            const double x = flow.x[i - 1] + (flow.x[i] - flow.x[i - 1]) * flow.y[i - 1] / (flow.y[i - 1] - flow.y[i]);
            c.threshold(x, "Formula breaks even at " + format("%.2f", x), 12.4);
        }
    c.save(folder + "/charts/headline_spread.svg");
}
void textbook_chart() {
    const auto rows = read_csv(folder + "/1_textbook_profits.csv");
    Chart c("In its own world, the formula halves risk for a little less profit", "Distribution of profit over all sessions, textbook orders", "Profit in one session", "Share of sessions, %");
    c.x_range(0, 130, {0, 20, 40, 60, 80, 100, 120});
    c.y_range(0, 24, {0, 4, 8, 12, 16, 20, 24});
    c.axes();
    const auto histogram = [&](const std::string& column, const std::string& name, const std::string& col) {
        Line l{name, col, {}, {}, {}, {}};
        for (int b = 0; b < 33; ++b) { l.x.push_back(4 * b + 2); l.y.push_back(0); }
        for (const Row& r : rows) { const int b = (int)std::floor(number(r, column) / 4); if (b >= 0 && b < 32) l.y[(std::size_t)b] += 100.0 / (double)rows.size(); }
        l.x.resize(32); l.y.resize(32);
        l.low.assign(32, 0); l.high = l.y;
        return l;
    };
    const Line s = histogram("symmetric", "Symmetric quotes", colour::orange), f = histogram("formula", "Avellaneda-Stoikov formula", colour::blue);
    c.legend({{f.name, f.colour}, {s.name, s.colour}});
    c.line(s); c.line(f);
    c.save(folder + "/charts/textbook_profit.svg");
}
void qq_chart() {
    const auto rows = where(read_csv(folder + "/qq.csv"), "date", "2026-12-15");
    Chart c("Clustering explains real order times far better than independent arrivals", "Waiting times on 15 December 2026, held-out hour. A perfect model lies on the grey line.",
            "Expected quantile, Exponential(1)", "Quantile in the data after removing the model's prediction");
    c.x_range(0, 4, {0, 1, 2, 3, 4});
    c.y_range(0, 8, {0, 1, 2, 3, 4, 5, 6, 7, 8});
    c.axes();
    c.line({"", "#9c9c9c", {0, 4}, {0, 4}, {}, {}});
    std::vector<Row> shown;
    for (const Row& r : rows) if (number(r, "expected") <= 4) shown.push_back(r);
    const Line p = line_of(shown, "Poisson", colour::orange, "expected", "poisson"), h = line_of(shown, "Hawkes", colour::blue, "expected", "hawkes");
    c.legend({{"Hawkes (orders trigger orders)", h.colour}, {"Poisson (independent orders)", p.colour}});
    c.line(p); c.line(h);
    c.save(folder + "/charts/hawkes_qq.svg");
}
void informed_chart() {
    const auto rows = where(read_csv(folder + "/5_informed.csv"), "horizon", "0.1");
    Chart c("Managing inventory is what protects against informed traders", "Mean profit in the tight market when informed traders see 10% of a session ahead",
            "Share of orders from informed traders, %", "Profit");
    c.x_range(0, 80, {0, 10, 20, 30, 40, 50, 60, 70, 80});
    c.y_range(-30, 20, {-30, -20, -10, 0, 10, 20});
    c.axes();
    std::vector<std::pair<std::string, std::string>> names;
    for (const auto& [key, name, col] : {std::tuple{"formula", "Formula", colour::blue}, {"symmetric", "Symmetric quotes", colour::orange}, {"improved", "Improved strategy", colour::aqua}}) {
        Line l{name, col, {}, {}, {}, {}};
        for (const Row& r : where(rows, "strategy", key)) {
            if (number(r, "mean_profit") < -30) break;
            l.x.push_back(number(r, "informed_share")); l.y.push_back(number(r, "mean_profit"));
        }
        names.push_back({name, col});
        c.line(l);
        for (std::size_t i = 0; i < l.x.size(); ++i) c.dot(l.x[i], l.y[i], col);
        for (std::size_t i = 1; i < l.x.size(); ++i)
            if (l.y[i - 1] > 0 && l.y[i] <= 0 && std::string(key) != "improved") {
                const double x = l.x[i - 1] + (l.x[i] - l.x[i - 1]) * l.y[i - 1] / (l.y[i - 1] - l.y[i]);
                c.note(x - 1, std::string(key) == "formula" ? -5 : -8.5, "breaks even at " + format("%.0f%%", x), "end");
            }
    }
    c.legend(names);
    c.save(folder + "/charts/informed_break_even.svg");
}
void columns_chart(const std::string& file, const std::string& title, const std::string& subtitle, const std::string& y_name, const std::vector<std::string>& groups,
                   const std::vector<std::tuple<std::string, std::string, std::vector<double>, std::vector<std::pair<double, double>>>>& series,
                   double low, double high, const std::vector<double>& ticks, const char* number_format) {
    Chart c(title, subtitle, "", y_name);
    c.y_range(low, high, ticks);
    c.x_range(0, 1, {});
    c.axes(false);
    const double band = (Chart::kRight - Chart::kLeft) / (double)groups.size(), width = std::min(24.0, band / (double)series.size() - 6);
    std::vector<std::pair<std::string, std::string>> names;
    for (std::size_t s = 0; s < series.size(); ++s) {
        const auto& [name, col, values, whiskers] = series[s];
        names.push_back({name, col});
        for (std::size_t g = 0; g < groups.size(); ++g) {
            const double gap = series.size() > 1 ? 14 : 2;
            const double px = Chart::kLeft + band * ((double)g + 0.5) + ((double)s - (double)(series.size() - 1) / 2) * (width + gap);
            c.column(px, width, values[g], col);
            const double top = whiskers.empty() ? values[g] : whiskers[g].second;
            if (!whiskers.empty()) c.whisker(px, whiskers[g].first, whiskers[g].second);
            c.text(px, c.y(std::max(0.0, top)) - 7, format(number_format, std::abs(values[g]) < 0.005 ? 0 : values[g]), colour::ink, 12, "middle");
        }
    }
    for (std::size_t g = 0; g < groups.size(); ++g) {     // a "|" in a name starts a second line
        const std::size_t cut = groups[g].find('|');
        const double px = Chart::kLeft + band * ((double)g + 0.5);
        c.text(px, Chart::kBottom + 20, groups[g].substr(0, cut), colour::muted, 12, "middle");
        if (cut != std::string::npos) c.text(px, Chart::kBottom + 36, groups[g].substr(cut + 1), colour::muted, 12, "middle");
    }
    if (series.size() > 1) c.legend(names);
    c.save(folder + "/charts/" + file);
}
void improvements_chart() {
    const auto rows = where(read_csv(folder + "/6_improvements.csv"), "world", "tight fitted flow (tuned here)");
    std::vector<double> gain; std::vector<std::pair<double, double>> range;
    for (std::size_t i = 1; i <= 4; ++i) { gain.push_back(number(rows[i], "gain")); range.push_back({number(rows[i], "gain_low"), number(rows[i], "gain_high")}); }
    columns_chart("improvements.svg", "Charging for the learned price impact is the change that matters", "Gain in risk-adjusted profit over the formula, flow fitted to Binance, unseen seeds, 95% intervals",
                  "Gain", {"Widen by|estimated impact", "Lean with|the flow", "Pause in|bursts", "Cap|inventory"}, {{"Gain", colour::blue, gain, range}}, -0.5, 2.5, {-0.5, 0, 0.5, 1, 1.5, 2, 2.5}, "%.2f");
}
void exchange_chart() {
    const auto rows = read_csv(folder + "/7_exchange.csv");
    const auto pick = [&](const std::string& strategy) {
        std::vector<double> out;
        for (const char* world : {"fitted flow: no book", "fitted flow: exchange tick 0.01", "fitted flow: exchange tick 0.02", "fitted flow: exchange tick 0.05", "fitted flow: exchange tick 0.10"})
            out.push_back(number(where(where(rows, "world", world), "strategy", strategy).at(0), "mean_profit"));
        return out;
    };
    columns_chart("exchange.svg", "On the exchange, the improvement shrinks as price steps get coarser", "Mean profit, tight market, order flow fitted to Binance", "Profit",
                  {"No book|(formula world)", "Exchange|tick 0.01", "Exchange|tick 0.02", "Exchange|tick 0.05", "Exchange|tick 0.10"},
                  {{"Formula", colour::blue, pick("formula"), {}}, {"Improved strategy", colour::aqua, pick("improved"), {}}}, 0, 8, {0, 2, 4, 6, 8}, "%.1f");
}

int main(int argc, char** argv) {
    if (argc > 1) folder = argv[1];
    std::filesystem::create_directories(folder + "/charts");
    spread_chart(); textbook_chart(); qq_chart(); informed_chart(); improvements_chart(); exchange_chart();
}
