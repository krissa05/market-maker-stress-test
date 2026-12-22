// Records the order book in action, with the formula quoting in it. Usage: animate [output.gif]
#include "exchange.hpp"
#include "gif.hpp"
#include <cstdio>

int main(int argc, char** argv) {
    enum : std::uint8_t { White, Ink, Grey, Pale, Blue, Orange, LightBlue, LightOrange };
    Gif gif(argc > 1 ? argv[1] : "book.gif", 760, 420, {0xFFFFFF, 0x191919, 0x777777, 0xE6E6E6, 0x257DE0, 0xF47230, 0xB6D5F8, 0xFBD0B8});
    World w; w.k = 6; w.self = 0.44; w.cross = 0.01; w.flow_r2 = 0.5;
    const ExchangeRules rules;
    const Session session = make_session(w, 4);

    std::vector<double> mids, held;                       // history for the panels on the right
    std::vector<std::pair<std::size_t, bool>> traded;     // when we traded, and whether we bought
    double before = 0;
    int frames = 0;
    const auto draw = [&](const ArrayBook<>& book, const Arrival& a, const OurOrder& bid, const OurOrder& ask, double inventory) {
        if (!mids.empty() && inventory != before) traded.push_back({mids.size() - 1, inventory > before});
        before = inventory;
        mids.push_back(a.mid_before); held.push_back(inventory);
        if (mids.size() > 150) return;
        ++frames;
        Canvas c(760, 420);
        // Left: every waiting order near the mid-price, one block each, oldest next to the price.
        c.text(20, 14, "ORDER BOOK", Ink);
        c.box(20, 36, 10, 10, LightBlue); c.text(34, 38, "BIDS", Grey, 1);
        c.box(74, 36, 10, 10, LightOrange); c.text(88, 38, "ASKS", Grey, 1);
        c.box(128, 36, 10, 10, Blue); c.box(142, 36, 10, 10, Orange); c.text(156, 38, "OUR QUOTES", Grey, 1);
        const Px centre = (Px)std::floor(a.mid_before / rules.tick);
        for (int row = 0; row < 56; ++row) {
            const Px px = centre + 28 - row;
            const int y = 54 + row * 6;
            char label[16]; std::snprintf(label, sizeof label, "%.2f", (double)px * rules.tick);
            if (px % 5 == 0) c.text(20, y - 1, label, Grey, 1);
            int x = 68;
            for (Side side : {Side::Buy, Side::Sell})
                book.for_each_at(side, px, [&](Id id, Qty) {
                    const bool ours = (bid.px && id == bid.id) || (ask.px && id == ask.id);
                    c.box(x, y, 20, 5, side == Side::Buy ? (ours ? Blue : LightBlue) : (ours ? Orange : LightOrange));
                    x += 23;
                });
        }
        c.box(20, 54 + 28 * 6 - 1, 230, 1, Ink);
        c.text(20, 402, a.side > 0 ? "NEXT ORDER: A BUYER" : "NEXT ORDER: A SELLER", Ink, 1);
        // Right: the mid-price with our trades, and what we hold.
        c.text(290, 14, "MID PRICE", Ink);
        c.box(430, 16, 10, 10, Blue); c.text(444, 18, "WE BOUGHT", Grey, 1);
        c.box(514, 16, 10, 10, Orange); c.text(528, 18, "WE SOLD", Grey, 1);
        double low = 1e9, high = -1e9;
        for (const Arrival& b : session.arrivals) if (b.t >= 0) { low = std::min(low, b.mid_before); high = std::max(high, b.mid_before); }
        const auto px = [](std::size_t i) { return 290 + (int)i * 3; };
        const auto price_y = [&](double p) { return 240 - (int)((p - low) / (high - low) * 190); };
        for (std::size_t i = 1; i < mids.size(); ++i) c.line(px(i - 1), price_y(mids[i - 1]), px(i), price_y(mids[i]), Grey);
        for (const auto& [i, bought] : traded) c.box(px(i) - 3, price_y(mids[i]) - 3, 7, 7, bought ? Blue : Orange);
        char text[48];
        std::snprintf(text, sizeof text, "INVENTORY %+.0f", inventory);
        c.text(290, 268, text, Ink);
        c.box(290, 340, 450, 1, Pale);
        for (std::size_t i = 0; i < held.size(); ++i) {
            const int h = (int)held[i] * 7;
            c.box(px(i), h > 0 ? 340 - h : 341, 2, std::abs(h), h > 0 ? Blue : Orange);
        }
        gif.frame(c, 12);
    };
    run_on_exchange(session, w, Settings{}, rules, nullptr, draw);
    std::printf("wrote %d frames\n", frames);
}
