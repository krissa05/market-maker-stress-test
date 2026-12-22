// The exchange's messages. Fixed size and trivially copyable, so they can go through a lock-free queue, be
// written to a journal file byte for byte, and be read back on the same machine.
#pragma once
#include "types.hpp"
#include <cstdint>
#include <type_traits>

// From traders to the exchange.
enum class Request : std::uint8_t { New, Market, Cancel, Modify };

struct Inbound {
    std::uint64_t sent_ns;                                // when the trader sent it; only used to measure latency
    Id id;                                                // the order this is about
    Px px;                                                // New and Modify
    Qty qty;                                              // New, Market and Modify
    Request type;
    Side side;                                            // New and Market
    Tif tif;                                              // New
    Owner owner;                                          // New and Market
};
static_assert(std::is_trivially_copyable_v<Inbound> && sizeof(Inbound) == 40);

// From the exchange to traders. Every Inbound gets exactly one answer (Accepted, Rejected, Cancelled or
// Modified), which comes after any trades the request caused.
enum class Report : std::uint8_t { Accepted, Rejected, Cancelled, Modified, Trade, SelfTradeCancel };

struct Outbound {
    std::uint64_t sent_ns;                                // copied from the request, to measure latency
    std::uint64_t seq;                                    // 1, 2, 3, ... with no gaps
    Id id;                                                // the request's order; for trades, the taker
    Id other;                                             // for trades, the maker
    Px px;
    Qty qty;
    Report kind;
};
static_assert(std::is_trivially_copyable_v<Outbound> && sizeof(Outbound) == 56);

// Best prices after a change, for the market data feed.
struct Top {
    std::uint64_t seq;                                    // the last report sequence number before this change
    Px bid, ask;                                          // 0 = nothing on that side
};
static_assert(std::is_trivially_copyable_v<Top>);

inline bool is_answer(Report r) { return r != Report::Trade && r != Report::SelfTradeCancel; }
