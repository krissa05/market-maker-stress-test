// The engine on its own thread, fed and drained through lock-free queues, as in a real exchange:
//
//   gateway thread --requests--> engine thread --reports-->     client thread
//   (sends, stamps time)        (journal, match) --market data--> (measures latency)
//
// Each thread spins on its queue instead of sleeping, so no request waits for the operating system to wake a
// thread. Latency is measured from the moment the gateway stamps a request to the moment the client thread
// reads its answer, so it includes both queue hops.
#pragma once
#include "engine.hpp"
#include "histogram.hpp"
#include "spsc_queue.hpp"
#include <chrono>
#include <thread>
#include <vector>
#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

inline std::uint64_t now_ns() {
    return (std::uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Keeps the calling thread on one core, so the scheduler does not move it and empty its caches. Best effort.
inline void pin_to_core(int core) {
#if defined(__linux__)
    if (core < 0) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    pthread_setaffinity_np(pthread_self(), sizeof set, &set);
#else
    (void)core;
#endif
}

struct PipelineOptions {
    double rate = 0;                                      // requests per second; 0 = as fast as possible
    Journal* journal = nullptr;                           // write-ahead journal, if any
    int cores[3] = {-1, -1, -1};                          // gateway, engine, client; -1 = let the system choose
};

struct PipelineResult {
    double seconds = 0;                                   // first request sent to last answer read
    std::uint64_t answers = 0, reports = 0, tops = 0;
    std::uint64_t digest = 0;                             // of the reports as the client saw them
    Histogram latency;                                    // nanoseconds, request to its answer
};

inline PipelineResult run_pipeline(Engine& engine, const std::vector<Inbound>& requests, const PipelineOptions& opt = {}) {
    SpscQueue<Inbound> in(1 << 14);
    SpscQueue<Outbound> out(1 << 16);
    SpscQueue<Top> md(1 << 14);
    const std::size_t n = requests.size();
    PipelineResult res;
    if (n == 0) return res;

    std::thread engine_thread([&] {
        pin_to_core(opt.cores[1]);
        Inbound r;
        for (std::size_t done = 0; done < n;) {
            if (!in.try_pop(r)) continue;
            if (opt.journal) opt.journal->append(r);
            engine.handle(r, [&](const Outbound& o) { while (!out.try_push(o)) {} },
                             [&](const Top& t) { while (!md.try_push(t)) {} });
            ++done;
        }
        if (opt.journal) opt.journal->flush();
    });
    std::uint64_t first_sent = 0;
    std::thread client_thread([&] {
        pin_to_core(opt.cores[2]);
        std::uint64_t digest = 1469598103934665603ull;   // the same fingerprint as Engine::digest
        Outbound o;
        Top t;
        while (res.answers < n) {
            if (out.try_pop(o)) {
                ++res.reports;
                for (std::uint64_t x : {o.seq, o.id, o.other, (std::uint64_t)o.px, (std::uint64_t)o.qty, (std::uint64_t)o.kind})
                    digest = (digest ^ x) * 1099511628211ull;
                if (is_answer(o.kind)) { res.latency.record(now_ns() - o.sent_ns); ++res.answers; }
            }
            if (md.try_pop(t)) ++res.tops;
        }
        while (md.try_pop(t)) ++res.tops;
        res.seconds = (double)(now_ns() - first_sent) / 1e9;
        res.digest = digest;
    });

    pin_to_core(opt.cores[0]);
    first_sent = now_ns();
    const double gap = opt.rate > 0 ? 1e9 / opt.rate : 0;
    for (std::size_t i = 0; i < n; ++i) {
        Inbound r = requests[i];
        if (gap > 0) while ((double)(now_ns() - first_sent) < gap * (double)i) {}   // keep to the schedule
        r.sent_ns = now_ns();
        while (!in.try_push(r)) {}
    }
    engine_thread.join();
    client_thread.join();
    return res;
}
