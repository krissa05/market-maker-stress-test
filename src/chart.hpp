// Draws simple charts as SVG files, which any browser opens.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace colour {
inline const std::string blue = "#257de0", orange = "#f47230", aqua = "#00b894";
inline const std::string ink = "#191919", muted = "#666666", grid = "#e6e6e6", surface = "#ffffff";
}
struct Line { std::string name, colour; std::vector<double> x, y, low, high; };   // low and high are optional

class Chart {
public:
    Chart(std::string title, std::string subtitle, std::string x_name, std::string y_name)
        : x_name_(std::move(x_name)), y_name_(std::move(y_name)) {
        text(kLeft - 48, 26, title, colour::ink, 17, "start", true);
        text(kLeft - 48, 47, subtitle, colour::muted, 13);
    }
    void x_range(double low, double high, std::vector<double> ticks, bool log = false) { x0_ = low; x1_ = high; x_ticks_ = std::move(ticks); log_ = log; }
    void y_range(double low, double high, std::vector<double> ticks) { y0_ = low; y1_ = high; y_ticks_ = std::move(ticks); }

    void axes(bool draw_x_ticks = true) {
        for (double v : y_ticks_) {
            segment(kLeft, y(v), kRight, y(v), v == 0 ? "#9c9c9c" : colour::grid, 1);
            text(kLeft - 8, y(v) + 4, label(v), colour::muted, 12, "end");
        }
        if (draw_x_ticks) for (double v : x_ticks_) text(x(v), kBottom + 20, label(v), colour::muted, 12, "middle");
        text((kLeft + kRight) / 2, kBottom + 44, x_name_, colour::muted, 13, "middle");
        text(kLeft - 48, kTop - 12, y_name_, colour::muted, 13);
    }
    void line(const Line& l) {
        if (!l.low.empty()) {
            body_ << "<path fill='" << l.colour << "' fill-opacity='0.12' d='M";
            for (std::size_t i = 0; i < l.x.size(); ++i) body_ << x(l.x[i]) << ' ' << y(l.high[i]) << ' ';
            for (std::size_t i = l.x.size(); i-- > 0;) body_ << x(l.x[i]) << ' ' << y(l.low[i]) << ' ';
            body_ << "Z'/>\n";
        }
        body_ << "<polyline fill='none' stroke='" << l.colour << "' stroke-width='2' stroke-linejoin='round' stroke-linecap='round' points='";
        for (std::size_t i = 0; i < l.x.size(); ++i) body_ << x(l.x[i]) << ',' << y(l.y[i]) << ' ';
        body_ << "'/>\n";
    }
    void dot(double vx, double vy, const std::string& c, double radius = 4) {
        body_ << "<circle cx='" << x(vx) << "' cy='" << y(vy) << "' r='" << radius << "' fill='" << c << "' stroke='" << colour::surface << "' stroke-width='2'/>\n";
    }
    void note(double vx, double vy, const std::string& s, const std::string& anchor = "start") { text(x(vx), y(vy), s, colour::ink, 13, anchor); }
    // A column between y = 0 and v, centred on pixel position px.
    void column(double px, double width, double v, const std::string& c) {
        const double a = y(std::max(0.0, v)), b = y(std::min(0.0, v)), r = std::min({4.0, (b - a), width / 2});
        if (v >= 0) body_ << "<path fill='" << c << "' d='M" << px - width / 2 << ' ' << b << " V" << a + r << " q0 " << -r << ' ' << r << ' ' << -r
                          << " H" << px + width / 2 - r << " q" << r << " 0 " << r << ' ' << r << " V" << b << " Z'/>\n";
        else body_ << "<path fill='" << c << "' d='M" << px - width / 2 << ' ' << a << " V" << b - r << " q0 " << r << ' ' << r << ' ' << r
                   << " H" << px + width / 2 - r << " q" << r << " 0 " << r << ' ' << -r << " V" << a << " Z'/>\n";
    }
    void whisker(double px, double low, double high) { segment(px, y(low), px, y(high), colour::ink, 1.5); }
    // A dashed vertical line with its name, for thresholds.
    void threshold(double vx, const std::string& s, double text_y) {
        body_ << "<line x1='" << x(vx) << "' x2='" << x(vx) << "' y1='" << kTop << "' y2='" << kBottom << "' stroke='" << colour::muted
              << "' stroke-width='1.5' stroke-dasharray='6 4'/>\n";
        text(x(vx) + 8, y(text_y), s, colour::ink, 13);
    }
    void legend(const std::vector<std::pair<std::string, std::string>>& items) {   // name, colour
        double px = kLeft;
        for (const auto& [name, c] : items) {
            body_ << "<rect x='" << px << "' y='" << 60 << "' width='12' height='12' rx='3' fill='" << c << "'/>\n";
            text(px + 18, 71, name, colour::ink, 13);
            px += 42 + 7.2 * (double)name.size();
        }
    }
    void text(double px, double py, const std::string& s, const std::string& c, int size, const std::string& anchor = "start", bool bold = false) {
        body_ << "<text x='" << px << "' y='" << py << "' fill='" << c << "' font-size='" << size << "' text-anchor='" << anchor << "'"
              << (bold ? " font-weight='600'" : "") << ">" << s << "</text>\n";
    }
    void save(const std::string& path) const {
        std::ofstream(path) << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 760 440' font-family='Helvetica, Arial, sans-serif'>\n"
                            << "<rect width='760' height='440' fill='" << colour::surface << "'/>\n" << body_.str() << "</svg>\n";
        std::printf("wrote %s\n", path.c_str());
    }
    double x(double v) const {
        const double share = log_ ? std::log(v / x0_) / std::log(x1_ / x0_) : (v - x0_) / (x1_ - x0_);
        return kLeft + share * (kRight - kLeft);
    }
    double y(double v) const { return kBottom - (v - y0_) / (y1_ - y0_) * (kBottom - kTop); }

    static constexpr double kLeft = 72, kRight = 730, kTop = 108, kBottom = 384;

private:
    std::ostringstream body_;
    std::string x_name_, y_name_;
    double x0_ = 0, x1_ = 1, y0_ = 0, y1_ = 1;
    std::vector<double> x_ticks_, y_ticks_;
    bool log_ = false;

    void segment(double a, double b, double c, double d, const std::string& s, double w) {
        body_ << "<line x1='" << a << "' y1='" << b << "' x2='" << c << "' y2='" << d << "' stroke='" << s << "' stroke-width='" << w << "'/>\n";
    }
    static std::string label(double v) { char b[32]; std::snprintf(b, sizeof b, "%g", v); return b; }
};
