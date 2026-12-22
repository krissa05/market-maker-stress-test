// Latency histogram with a fixed relative precision, in the spirit of HdrHistogram.
//
// Values below 32 get a bucket each. Above that, every power of two is cut into 16 equal buckets, so a bucket
// is never wider than 1/16 of the values in it. Recording is a few instructions and never allocates, so it can
// sit on the measured path; a sorted list of every latency could not.
#pragma once
#include <array>
#include <bit>
#include <cstdint>

class Histogram {
public:
    void record(std::uint64_t v) { ++counts_[index(v)]; ++total_; if (v > max_) max_ = v; }
    std::uint64_t count() const { return total_; }
    std::uint64_t max() const { return max_; }
    // The smallest bucket value with at least fraction q of the recorded values at or below its bucket.
    std::uint64_t quantile(double q) const {
        if (total_ == 0) return 0;
        const double target = q * (double)total_;
        std::uint64_t seen = 0;
        for (std::size_t i = 0; i < kBuckets; ++i)
            if ((seen += counts_[i]) >= target && seen > 0) return i == kBuckets - 1 ? max_ : midpoint(i);
        return max_;
    }
    void merge(const Histogram& o) {
        for (std::size_t i = 0; i < kBuckets; ++i) counts_[i] += o.counts_[i];
        total_ += o.total_;
        if (o.max_ > max_) max_ = o.max_;
    }

    static constexpr std::size_t kSub = 16;
    static std::size_t index(std::uint64_t v) {
        if (v < 2 * kSub) return (std::size_t)v;
        const int shift = std::bit_width(v) - 5;          // v >> shift lies in [16, 31]
        const std::size_t i = 2 * kSub + (std::size_t)(shift - 1) * kSub + (std::size_t)((v >> shift) - kSub);
        return i < kBuckets ? i : kBuckets - 1;
    }
    static std::uint64_t lowest(std::size_t i) {          // smallest value that lands in bucket i
        if (i < 2 * kSub) return i;
        const std::size_t shift = (i - 2 * kSub) / kSub + 1;
        return (std::uint64_t)(kSub + (i - 2 * kSub) % kSub) << shift;
    }

private:
    static constexpr std::size_t kBuckets = 2 * kSub + 59 * kSub;   // covers every 64-bit value
    std::array<std::uint64_t, kBuckets> counts_{};
    std::uint64_t total_ = 0, max_ = 0;
    static std::uint64_t midpoint(std::size_t i) { return i < 2 * kSub ? i : (lowest(i) + lowest(i + 1) - 1) / 2; }
};
