// The threaded pipeline: queue, histogram, engine reports, determinism and journal replay.
// Built twice in CI: once with the address and undefined-behaviour sanitizers, once with the thread sanitizer.
#include "check.hpp"
#include "pipeline.hpp"
#include "request_flow.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

void queue_keeps_order_across_threads() {
    SpscQueue<std::uint64_t> q(1024);                     // small, so it is often full and often empty
    constexpr std::uint64_t n = 2000000;
    std::thread producer([&] { for (std::uint64_t i = 1; i <= n; ++i) while (!q.try_push(i)) {} });
    std::uint64_t expected = 1, v = 0;
    bool in_order = true;
    while (expected <= n) if (q.try_pop(v)) in_order &= v == expected++;
    producer.join();
    CHECK(in_order && !q.try_pop(v));
}
void queue_reports_full_and_empty() {
    SpscQueue<int> q(4); int v = 0;
    CHECK(!q.try_pop(v));
    for (int i = 0; i < 4; ++i) CHECK(q.try_push(i));
    CHECK(!q.try_push(9));
    CHECK(q.try_pop(v) && v == 0 && q.try_push(4));
    for (int i = 1; i <= 4; ++i) CHECK(q.try_pop(v) && v == i);
    CHECK(!q.try_pop(v));
}
void histogram_quantiles_are_within_one_bucket() {
    std::mt19937_64 g(5); std::lognormal_distribution<double> d(6, 1.2);
    std::vector<std::uint64_t> v; Histogram h;
    for (int i = 0; i < 200000; ++i) { v.push_back((std::uint64_t)d(g)); h.record(v.back()); }
    std::sort(v.begin(), v.end());
    for (double q : {0.5, 0.9, 0.99, 0.999}) {
        const double exact = (double)v[(std::size_t)std::ceil(q * (double)v.size()) - 1], got = (double)h.quantile(q);
        CHECK(std::abs(got - exact) <= exact / 16 + 1);
    }
    CHECK(h.max() == v.back() && h.count() == v.size());
    for (std::uint64_t x : {0ull, 31ull, 32ull, 33ull, 1000ull, 123456789ull, ~0ull})   // every value lands in a bucket that holds it
        CHECK(Histogram::lowest(Histogram::index(x)) <= x);
}
void every_request_gets_one_answer_after_its_trades() {
    Engine e(1, 20000);
    const auto reqs = request_flow(50000, 1);
    std::uint64_t answers = 0, trades = 0;
    bool answer_last = true;
    for (const Inbound& r : reqs) {
        int answers_now = 0; bool last_was_answer = false;
        e.handle(r, [&](const Outbound& o) {
            last_was_answer = is_answer(o.kind);
            answers_now += last_was_answer;
            trades += o.kind == Report::Trade;
            CHECK(o.kind != Report::Trade || o.qty > 0);
        }, [](const Top&) {});
        answers += answers_now == 1;
        answer_last &= last_was_answer;
    }
    CHECK(answers == reqs.size() && answer_last && trades > 1000);
}
void reports_agree_with_the_book() {
    Engine e(1, 20000); ArrayBook<> b(1, 20000); std::vector<Fill> f;
    for (const Inbound& r : request_flow(50000, 2)) {
        f.clear();
        const Order o{r.id, r.side, r.px, r.qty, r.owner};
        if (r.type == Request::New) b.submit(o, r.tif, f);
        else if (r.type == Request::Market) b.market(o, f);
        else if (r.type == Request::Cancel) b.cancel(r.id);
        else b.modify(r.id, r.px, r.qty, f);
        std::size_t k = 0; bool same = true;
        e.handle(r, [&](const Outbound& x) {
            if (is_answer(x.kind)) return;
            same &= k < f.size() && x.id == f[k].taker && x.other == f[k].maker && x.px == f[k].px && x.qty == f[k].qty;
            ++k;
        }, [](const Top&) {});
        if (!same || k != f.size()) { CHECK(!"reports differ from the book's fills"); return; }
    }
    CHECK(e.book().size() == b.size() && e.book().best_bid() == b.best_bid() && e.book().best_ask() == b.best_ask());
}
void threads_change_nothing_but_timing() {
    const auto reqs = request_flow(300000, 3);
    Engine alone(1, 20000), threaded(1, 20000);
    for (const Inbound& r : reqs) alone.handle(r, [](const Outbound&) {}, [](const Top&) {});
    const PipelineResult res = run_pipeline(threaded, reqs);
    CHECK(res.answers == reqs.size() && res.reports == alone.reports());
    CHECK(res.digest == alone.digest() && threaded.digest() == alone.digest());
    CHECK(res.latency.count() == reqs.size() && res.tops > 0);
}
void journal_replay_rebuilds_the_same_book() {
    const auto reqs = request_flow(200000, 4);
    const char* path = "test_journal.bin";
    Engine live(1, 20000);
    { Journal j(path); PipelineOptions o; o.journal = &j; run_pipeline(live, reqs, o); }
    const auto saved = Journal::read(path);
    std::remove(path);
    CHECK(saved.size() == reqs.size());
    Engine replayed(1, 20000);                            // as after a restart
    for (const Inbound& r : saved) replayed.handle(r, [](const Outbound&) {}, [](const Top&) {});
    CHECK(replayed.digest() == live.digest() && replayed.book().size() == live.book().size());
    CHECK(replayed.book().best_bid() == live.book().best_bid() && replayed.book().best_ask() == live.book().best_ask());
}
void paced_sending_keeps_to_the_rate() {
    const auto reqs = request_flow(20000, 6);
    Engine e(1, 20000); PipelineOptions o; o.rate = 200000;   // 0.1 s of requests
    const PipelineResult res = run_pipeline(e, reqs, o);
    CHECK(res.seconds >= 0.095 && res.answers == reqs.size());
}

int main() {
    run("queue_keeps_order_across_threads", queue_keeps_order_across_threads);
    run("queue_reports_full_and_empty", queue_reports_full_and_empty);
    run("histogram_quantiles_are_within_one_bucket", histogram_quantiles_are_within_one_bucket);
    run("every_request_gets_one_answer_after_its_trades", every_request_gets_one_answer_after_its_trades);
    run("reports_agree_with_the_book", reports_agree_with_the_book);
    run("threads_change_nothing_but_timing", threads_change_nothing_but_timing);
    run("journal_replay_rebuilds_the_same_book", journal_replay_rebuilds_the_same_book);
    run("paced_sending_keeps_to_the_rate", paced_sending_keeps_to_the_rate);
    if (g_failures) std::printf("%d checks failed\n", g_failures); else std::printf("all passed\n");
    return g_failures != 0;
}
