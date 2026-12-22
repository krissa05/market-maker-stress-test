// Speed test: the same pre-generated events through each book.
// Usage: bench [repetitions]   (default 5; the table shows medians)
//
// Throughput comes from runs with no clock inside the loop. Latency comes from separate runs that read
// the clock around every event, so it includes the cost of reading the clock, printed at the top.
#include "workload.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <new>
#if defined(__x86_64__)
#include <x86intrin.h>
#endif

static std::size_t g_allocs = 0;                          // counts every heap allocation in the program
#if defined(__GNUC__)
#define NOINLINE __attribute__((noinline))                // inlining these triggers false GCC warnings
#else
#define NOINLINE
#endif
NOINLINE void* operator new(std::size_t n) { ++g_allocs; if (void* p = std::malloc(n)) return p; throw std::bad_alloc(); }
NOINLINE void operator delete(void* p) noexcept { std::free(p); }
NOINLINE void operator delete(void* p, std::size_t) noexcept { std::free(p); }

using Clock = std::chrono::steady_clock;
inline std::uint64_t ticks() {
#if defined(__x86_64__)
    _mm_lfence(); const std::uint64_t t = __rdtsc(); _mm_lfence(); return t;   // fences stop reordering
#else
    return (std::uint64_t)std::chrono::nanoseconds(Clock::now().time_since_epoch()).count();
#endif
}
double seconds_since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }
double measure_ns_per_tick() {
    const auto t = Clock::now(); const auto a = ticks();
    while (seconds_since(t) < 0.2) {}
    return seconds_since(t) * 1e9 / (double)(ticks() - a);
}
template <class T> T at(std::vector<T> v, double q) {     // q-quantile
    const auto k = v.begin() + (std::ptrdiff_t)(q * (double)(v.size() - 1));
    std::nth_element(v.begin(), k, v.end());
    return *k;
}

struct Result { std::vector<double> mps, p50, p99, p999; double allocs = 0; std::uint64_t check = 0; };

template <class Make> void measure(const Workload& w, Make make, double ns_per_tick, Result& r) {
    std::vector<Fill> f; f.reserve(4096);
    r.check = 0;
    {   auto b = make();
        for (const auto& e : w.setup) { f.clear(); apply(b, e, f); }
        const std::size_t before = g_allocs;
        const auto t = Clock::now();
        for (const auto& e : w.timed) {
            f.clear(); apply(b, e, f);
            for (const auto& x : f) r.check = r.check * 31 + x.maker + (std::uint64_t)x.qty;
        }
        r.mps.push_back((double)w.timed.size() / seconds_since(t) / 1e6);
        r.allocs = (double)(g_allocs - before) / (double)w.timed.size();
        r.check = r.check * 31 + b.size();
    }
    {   auto b = make();
        for (const auto& e : w.setup) { f.clear(); apply(b, e, f); }
        std::vector<std::uint32_t> t; t.reserve(w.timed.size());
        for (const auto& e : w.timed) {
            f.clear();
            const auto a = ticks(); apply(b, e, f); const auto z = ticks();
            t.push_back((std::uint32_t)std::min<std::uint64_t>(z - a, 0xFFFFFFFFu));
        }
        r.p50.push_back(at(t, 0.5) * ns_per_tick);
        r.p99.push_back(at(t, 0.99) * ns_per_tick);
        r.p999.push_back(at(t, 0.999) * ns_per_tick);
    }
}

int main(int argc, char** argv) {
    const int reps = argc > 1 ? std::max(1, std::atoi(argv[1])) : 5;
    const double npt = measure_ns_per_tick();
    std::vector<std::uint64_t> empty;
    for (int i = 0; i < 100000; ++i) { const auto a = ticks(); empty.push_back(ticks() - a); }
    std::printf("clock cost included in latencies: %.0f ns; medians of %d runs of %d events\n",
                (double)at(empty, 0.5) * npt, reps, kEvents);

    const Workload loads[] = {handbook(), steady("steady, 1k live orders", 1000, 10), steady("steady, 100k live orders", 100000, 100)};
    const char* names[] = {"map + list", "array + pool, std hash", "array + pool, flat hash"};
    for (const auto& w : loads) {
        Result r[3];
        for (int i = 0; i < reps; ++i) {                  // interleaved, so slow drift hits every book alike
            measure(w, [] { return MapBook{}; }, npt, r[0]);
            measure(w, [] { return ArrayBook<StdIndex>(kMinPx, kMaxPx, 1 << 18); }, npt, r[1]);
            measure(w, [] { return ArrayBook<>(kMinPx, kMaxPx, 1 << 18); }, npt, r[2]);
        }
        std::printf("\n%s (%zu live at the end)\n%-26s %9s %7s %7s %7s %8s %12s\n", w.name, w.live_at_end,
                    "book", "M ev/s", "p50 ns", "p99 ns", "p99.9", "speedup", "allocs/event");
        for (int k = 0; k < 3; ++k) {
            std::printf("%-26s %9.2f %7.0f %7.0f %7.0f %7.1fx %12.2f\n", names[k], at(r[k].mps, .5), at(r[k].p50, .5),
                        at(r[k].p99, .5), at(r[k].p999, .5), at(r[k].mps, .5) / at(r[0].mps, .5), r[k].allocs);
            if (r[k].check != r[0].check) { std::printf("ERROR: books disagree on the fills\n"); return 1; }
        }
    }
}
