// Types shared by every book. Prices are integer ticks: never use doubles as prices.
#pragma once
#include <cstdint>

enum class Side : std::uint8_t { Buy, Sell };
using Id = std::uint64_t; using Px = std::int64_t; using Qty = std::int64_t;
using Owner = std::uint16_t;                              // which trader sent an order; 0 = anonymous

// How long an order may wait in the book.
//   Gtc       good till cancelled: trades what it can, the rest waits in the book
//   Ioc       immediate or cancel: trades what it can, the rest is dropped
//   Fok       fill or kill: trades in full at once, or is rejected and nothing happens
//   PostOnly  must not trade on arrival: rejected if it would cross, otherwise waits like Gtc
enum class Tif : std::uint8_t { Gtc, Ioc, Fok, PostOnly };

struct Order { Id id; Side side; Px px; Qty qty; Owner owner = 0; };

// A trade between a resting order (maker) and an arriving one (taker), at the maker's price.
// Self-trade prevention: when both orders have the same non-zero owner, they do not trade. The resting order is
// cancelled instead, and this is reported as a fill of quantity 0, so the owner learns that its order is gone.
struct Fill  { Id maker; Id taker; Px px; Qty qty; bool operator==(const Fill&) const = default; };
