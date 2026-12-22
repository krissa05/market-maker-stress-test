// Speed of the threaded pipeline, measured from the moment a request is stamped to the moment its answer is read
// on another thread: two queue hops, the journal write if any, and the matching.
// Usage: pipeline_bench [requests per run] [gateway core] [engine core] [client core]
//   default 2000000 requests, no pinning. On Linux, pin to three different physical cores for stable numbers.
//
// Two kinds of run:
//   - steady load: requests sent on a fixed schedule, as an exchange sees them. Latency here is what a trader
//     would see. Each rate runs twice, with and without the journal.
//   - flat out: requests sent as fast as the gateway can. This gives the most the pipeline can handle; latency
//     here is mostly time spent waiting in the queue, so it is not reported.
#include "pipeline.hpp"
#include "request_flow.hpp"
#include <cstdio>
#include <cstdlib>

int main(int argc, char** argv) {
    const std::size_t n = argc > 1 ? (std::size_t)std::atoll(argv[1]) : 2000000;
    PipelineOptions base;
    for (int i = 0; i < 3; ++i) base.cores[i] = argc > 2 + i ? std::atoi(argv[2 + i]) : -1;
    const auto reqs = request_flow(n, 11);

    {   Engine warm(1, 20000);                            // first run pays for page faults; do not report it
        run_pipeline(warm, std::vector<Inbound>(reqs.begin(), reqs.begin() + (std::ptrdiff_t)std::min<std::size_t>(n, 200000)), base);
    }
    std::uint64_t digest = 0;
    bool consistent = true;

    std::printf("pipeline: gateway -> engine -> client, %zu requests per run\n\n", n);
    std::printf("%-28s %10s %8s %8s %8s %8s %8s\n", "run", "M req/s", "p50 ns", "p90 ns", "p99 ns", "p99.9", "max us");
    for (double rate : {100e3, 1e6}) {
        for (bool journal : {false, true}) {
            Engine e(1, 20000);
            PipelineOptions o = base; o.rate = rate;
            Journal j("pipeline_bench_journal.bin");
            if (journal) o.journal = &j;
            const std::size_t m = std::min<std::size_t>(n, (std::size_t)(rate * 2));   // at most 2 seconds
            const std::vector<Inbound> part(reqs.begin(), reqs.begin() + (std::ptrdiff_t)m);
            const PipelineResult r = run_pipeline(e, part, o);
            char name[64];
            std::snprintf(name, sizeof name, "steady %.0fk/s%s", rate / 1e3, journal ? " + journal" : "");
            const Histogram& h = r.latency;
            std::printf("%-28s %10.2f %8llu %8llu %8llu %8llu %8.1f\n", name, (double)m / r.seconds / 1e6,
                        (unsigned long long)h.quantile(0.5), (unsigned long long)h.quantile(0.9),
                        (unsigned long long)h.quantile(0.99), (unsigned long long)h.quantile(0.999), (double)h.max() / 1e3);
            consistent &= r.digest == e.digest();
        }
    }
    std::remove("pipeline_bench_journal.bin");
    for (int rep = 0; rep < 3; ++rep) {
        Engine e(1, 20000);
        const PipelineResult r = run_pipeline(e, reqs, base);
        std::printf("%-28s %10.2f %8s %8s %8s %8s %8s\n", "flat out", (double)n / r.seconds / 1e6, "-", "-", "-", "-", "-");
        if (rep == 0) digest = e.digest(); else consistent &= e.digest() == digest;
        consistent &= r.digest == e.digest();
    }
    std::printf("\n%s\n", consistent ? "every run: the client saw exactly the reports the engine sent"
                                     : "ERROR: reports differ between runs");
    return !consistent;
}
