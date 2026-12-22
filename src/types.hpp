// Types shared by every book. Prices are integer ticks: never use doubles as prices.
#pragma once
#include <cstdint>

enum class Side : std::uint8_t { Buy, Sell };
using Id = std::uint64_t; using Px = std::int64_t; using Qty = std::int64_t;

struct Order { Id id; Side side; Px px; Qty qty; };
struct Fill  { Id maker; Id taker; Px px; Qty qty; bool operator==(const Fill&) const = default; };
