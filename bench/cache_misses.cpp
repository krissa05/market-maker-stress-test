// Counts simulated cache misses per event for one book. Run it under Cachegrind (3.22 or newer):
//   valgrind --tool=cachegrind --cache-sim=yes --instr-at-start=no --cachegrind-out-file=/dev/null
//            --D1=32768,8,64 --LL=8388608,16,64 ./cache_misses <map|std|flat>
// Only the timed events are counted. The cache sizes above are those of an i5-10300H.
#include "workload.hpp"
#include <cstdio>
#include <cstring>
#include <valgrind/cachegrind.h>

template <class Book> void replay(Book b, const Workload& w) {
    std::vector<Fill> f; f.reserve(4096);
    for (const auto& e : w.setup) { f.clear(); apply(b, e, f); }
    CACHEGRIND_START_INSTRUMENTATION;
    for (const auto& e : w.timed) { f.clear(); apply(b, e, f); }
    CACHEGRIND_STOP_INSTRUMENTATION;
    std::printf("%zu events, %zu live at the end\n", w.timed.size(), b.size());
}
int main(int argc, char** argv) {
    const char* book = argc > 1 ? argv[1] : "flat";
    const Workload w = steady("steady, 100k live orders", 100000, 100);
    if (!std::strcmp(book, "map"))      replay(MapBook{}, w);
    else if (!std::strcmp(book, "std")) replay(ArrayBook<StdIndex>(kMinPx, kMaxPx, 1 << 18), w);
    else                                replay(ArrayBook<>(kMinPx, kMaxPx, 1 << 18), w);
}
