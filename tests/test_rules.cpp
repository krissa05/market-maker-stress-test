// Hand-checked matching rules. Every test runs on every book.
#include "array_book.hpp"
#include "check.hpp"
#include "map_book.hpp"
#include <random>
#include <type_traits>
#include <unordered_map>

using Fills = std::vector<Fill>;
constexpr Side B = Side::Buy, S = Side::Sell;

template <class Book> Book make() {
    if constexpr (std::is_same_v<Book, MapBook>) return Book{};
    else return Book(1, 1000, 4);          // tiny pool, so tests also cover growth
}

template <class Book> void resting_order_sets_best_price() {
    auto b = make<Book>(); Fills f;
    CHECK(b.best_bid() == 0 && b.best_ask() == 0);
    CHECK(b.limit({1, B, 99, 5}, f) && b.limit({2, B, 98, 5}, f));
    CHECK(b.limit({3, S, 101, 5}, f) && b.limit({4, S, 102, 5}, f));
    CHECK(f.empty() && b.best_bid() == 99 && b.best_ask() == 101 && b.size() == 4);
}
template <class Book> void same_price_fills_oldest_first() {
    auto b = make<Book>(); Fills f;
    b.limit({1, S, 101, 5}, f); b.limit({2, S, 101, 5}, f);
    b.limit({3, B, 101, 7}, f);
    CHECK((f == Fills{{1, 3, 101, 5}, {2, 3, 101, 2}}));
    CHECK(b.size() == 1 && b.best_bid() == 0);
}
template <class Book> void better_price_fills_before_older_order() {
    auto b = make<Book>(); Fills f;
    b.limit({1, B, 98, 5}, f); b.limit({2, B, 99, 5}, f);
    b.limit({3, S, 98, 6}, f);
    CHECK((f == Fills{{2, 3, 99, 5}, {1, 3, 98, 1}}));
}
template <class Book> void trade_uses_resting_price() {
    auto b = make<Book>(); Fills f;
    b.limit({1, S, 100, 5}, f);
    b.limit({2, B, 110, 5}, f);
    CHECK((f == Fills{{1, 2, 100, 5}}));
}
template <class Book> void limit_remainder_rests_at_its_limit() {
    auto b = make<Book>(); Fills f;
    b.limit({1, S, 100, 2}, f); b.limit({2, S, 105, 2}, f);
    b.limit({3, B, 103, 5}, f);
    CHECK((f == Fills{{1, 3, 100, 2}}));
    CHECK(b.best_bid() == 103 && b.best_ask() == 105);
}
template <class Book> void market_remainder_is_discarded() {
    auto b = make<Book>(); Fills f;
    b.limit({1, B, 99, 2}, f);
    CHECK(b.market({2, S, 0, 5}, f));
    CHECK((f == Fills{{1, 2, 99, 2}}) && b.size() == 0 && b.best_ask() == 0);
}
template <class Book> void partial_fill_keeps_queue_position() {
    auto b = make<Book>(); Fills f;
    b.limit({1, S, 101, 5}, f); b.limit({2, S, 101, 5}, f);
    b.market({3, B, 0, 2}, f); f.clear();
    b.market({4, B, 0, 4}, f);
    CHECK((f == Fills{{1, 4, 101, 3}, {2, 4, 101, 1}}));
}
template <class Book> void cancel_from_front_middle_and_back() {
    auto b = make<Book>(); Fills f;
    for (Id i = 1; i <= 5; ++i) b.limit({i, S, 101, 1}, f);
    CHECK(b.cancel(1) && b.cancel(3) && b.cancel(5));
    b.market({9, B, 0, 9}, f);
    CHECK((f == Fills{{2, 9, 101, 1}, {4, 9, 101, 1}}));
}
template <class Book> void cancelling_last_order_moves_best_price() {
    auto b = make<Book>(); Fills f;
    b.limit({1, B, 900, 1}, f); b.limit({2, B, 5, 1}, f);      // far apart
    CHECK(b.cancel(1) && b.best_bid() == 5);
    CHECK(b.cancel(2) && b.best_bid() == 0);
    b.limit({3, S, 5, 1}, f); b.limit({4, S, 1000, 1}, f);
    CHECK(b.cancel(3) && b.best_ask() == 1000);
}
template <class Book> void cancel_of_unknown_or_dead_order_fails() {
    auto b = make<Book>(); Fills f;
    CHECK(!b.cancel(7));
    b.limit({1, S, 101, 1}, f); b.market({2, B, 0, 1}, f);
    CHECK(!b.cancel(1));                                       // already filled
    b.limit({3, S, 101, 1}, f);
    CHECK(b.cancel(3) && !b.cancel(3));                        // already cancelled
}
template <class Book> void invalid_orders_are_rejected() {
    auto b = make<Book>(); Fills f;
    b.limit({1, S, 101, 5}, f);
    CHECK(!b.limit({1, B, 101, 5}, f));                        // id is live
    CHECK(!b.market({1, B, 0, 5}, f));                         // id is live
    CHECK(!b.limit({2, B, 101, 0}, f) && !b.limit({2, B, 101, -1}, f));
    CHECK(!b.limit({2, B, 0, 1}, f) && !b.limit({2, B, -5, 1}, f));
    CHECK(!b.market({2, B, 0, 0}, f));
    CHECK(f.empty() && b.size() == 1 && b.best_ask() == 101);
}

template <class Book> void all_rules(const char* name) {
    std::printf("-- %s\n", name);
#define T(t) run(#t, t<Book>)
    T(resting_order_sets_best_price); T(same_price_fills_oldest_first);
    T(better_price_fills_before_older_order); T(trade_uses_resting_price);
    T(limit_remainder_rests_at_its_limit); T(market_remainder_is_discarded);
    T(partial_fill_keeps_queue_position); T(cancel_from_front_middle_and_back);
    T(cancelling_last_order_moves_best_price); T(cancel_of_unknown_or_dead_order_fails);
    T(invalid_orders_are_rejected);
#undef T
}

void array_book_rejects_prices_outside_its_band() {
    ArrayBook<> b(100, 200); Fills f;
    CHECK(b.limit({1, S, 200, 1}, f) && b.limit({2, B, 100, 1}, f));   // edges are valid
    CHECK(!b.limit({3, B, 201, 1}, f) && !b.limit({3, S, 99, 1}, f));
    CHECK(f.empty() && b.size() == 2);
}
void orders_at_a_price_are_listed_oldest_first() {
    ArrayBook<> b(1, 1000); Fills f;
    b.limit({5, B, 50, 2}, f); b.limit({3, B, 50, 7}, f); b.limit({4, B, 51, 1}, f);
    std::vector<std::pair<Id, Qty>> seen;
    b.for_each_at(B, 50, [&](Id id, Qty q) { seen.push_back({id, q}); });
    CHECK((seen == std::vector<std::pair<Id, Qty>>{{5, 2}, {3, 7}}));
}
void flat_index_agrees_with_unordered_map() {
    FlatIndex x(4); std::unordered_map<Id, std::uint32_t> ref;
    std::mt19937_64 g(3);
    for (std::uint32_t i = 0; i < 200000; ++i) {
        const Id id = i % 2 ? g() % 3000 : (g() % 60) << 40;   // dense ids, and ids whose low bits all collide
        const auto it = ref.find(id);
        if (x.find(id) != (it == ref.end() ? FlatIndex::kNil : it->second)) { CHECK(!"lookup differs"); return; }
        if (it == ref.end()) { x.insert(id, i); ref[id] = i; }
        else                 { x.erase(id); ref.erase(it); }
        if (x.size() != ref.size()) { CHECK(!"size differs"); return; }
    }
}

int main() {
    all_rules<MapBook>("MapBook");
    all_rules<ArrayBook<>>("ArrayBook<FlatIndex>");
    all_rules<ArrayBook<StdIndex>>("ArrayBook<StdIndex>");
    std::printf("-- ArrayBook only\n");
    run("array_book_rejects_prices_outside_its_band", array_book_rejects_prices_outside_its_band);
    run("orders_at_a_price_are_listed_oldest_first", orders_at_a_price_are_listed_oldest_first);
    run("flat_index_agrees_with_unordered_map", flat_index_agrees_with_unordered_map);
    if (g_failures) std::printf("%d checks failed\n", g_failures); else std::printf("all passed\n");
    return g_failures != 0;
}
