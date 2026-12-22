// Reads one day of Binance aggTrades on standard input and prints the quietest two hours as
// "microseconds,side,price", one line per market order. Used by scripts/download_data.sh.
#include "trades.hpp"
#include <iostream>

int main() {
    const auto orders = quietest_two_hours(read_agg_trades(std::cin));
    std::puts("us,side,price");
    for (const auto& o : orders) std::printf("%lld,%d,%.2f\n", o.us, o.side, o.price);
}
