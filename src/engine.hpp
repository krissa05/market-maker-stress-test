// The matching engine as a service: requests in, reports and market data out.
//
// Engine is plain single-threaded code with no clocks and no randomness, so the same requests always give the
// same reports. That is what makes the journal work: write every request to a file before handling it, and after
// a crash, replaying the file rebuilds the exact same book. It is also what the threaded pipeline is tested
// against: running Engine on its own thread must change nothing but the timing.
#pragma once
#include "array_book.hpp"
#include "protocol.hpp"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

class Engine {
public:
    Engine(Px min_px, Px max_px, std::size_t expected_orders = 1 << 16) : book_(min_px, max_px, expected_orders) {
        fills_.reserve(1024);
    }

    // Handles one request. emit(const Outbound&) gets the reports, publish(const Top&) gets new best prices.
    template <class Emit, class Publish>
    void handle(const Inbound& r, Emit&& emit, Publish&& publish) {
        fills_.clear();
        bool ok = false;
        const Order o{r.id, r.side, r.px, r.qty, r.owner};
        switch (r.type) {
            case Request::New:    ok = book_.submit(o, r.tif, fills_); break;
            case Request::Market: ok = book_.market(o, fills_); break;
            case Request::Cancel: ok = book_.cancel(r.id); break;
            case Request::Modify: ok = book_.modify(r.id, r.px, r.qty, fills_); break;
        }
        for (const Fill& f : fills_)
            send(emit, {r.sent_ns, 0, f.taker, f.maker, f.px, f.qty, f.qty ? Report::Trade : Report::SelfTradeCancel});
        const Report answer = !ok ? Report::Rejected : r.type == Request::Cancel ? Report::Cancelled
                            : r.type == Request::Modify ? Report::Modified : Report::Accepted;
        send(emit, {r.sent_ns, 0, r.id, 0, r.px, r.qty, answer});
        if (book_.best_bid() != top_.bid || book_.best_ask() != top_.ask) {
            top_ = {seq_, book_.best_bid(), book_.best_ask()};
            publish(top_);
        }
    }
    std::uint64_t reports() const { return seq_; }
    // A fingerprint of every report so far, timestamps left out. Two runs agree exactly if their digests agree.
    std::uint64_t digest() const { return digest_; }
    const ArrayBook<>& book() const { return book_; }

private:
    ArrayBook<> book_;
    std::vector<Fill> fills_;
    Top top_{0, 0, 0};
    std::uint64_t seq_ = 0, digest_ = 1469598103934665603ull;   // FNV-1a offset basis

    template <class Emit> void send(Emit& emit, Outbound out) {
        out.seq = ++seq_;
        for (std::uint64_t x : {out.seq, out.id, out.other, (std::uint64_t)out.px, (std::uint64_t)out.qty, (std::uint64_t)out.kind})
            digest_ = (digest_ ^ x) * 1099511628211ull;         // FNV-1a over whole words
        emit(out);
    }
};

// An append-only file of requests. Written before each request is handled ("write-ahead"), so nothing that
// was answered can be missing from it.
class Journal {
public:
    explicit Journal(const std::string& path) : f_(std::fopen(path.c_str(), "wb")) {
        if (!f_) throw std::runtime_error("cannot write " + path);
        std::setvbuf(f_, nullptr, _IOFBF, 1 << 20);
    }
    ~Journal() { if (f_) std::fclose(f_); }
    Journal(const Journal&) = delete;
    Journal& operator=(const Journal&) = delete;
    void append(const Inbound& r) {
        if (std::fwrite(&r, sizeof r, 1, f_) != 1) throw std::runtime_error("journal write failed");
    }
    void flush() { std::fflush(f_); }

    static std::vector<Inbound> read(const std::string& path) {
        std::FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) throw std::runtime_error("cannot read " + path);
        std::vector<Inbound> out;
        Inbound r;
        while (std::fread(&r, sizeof r, 1, f) == 1) out.push_back(r);
        std::fclose(f);
        return out;
    }

private:
    std::FILE* f_;
};
