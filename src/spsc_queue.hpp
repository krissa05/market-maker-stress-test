// A lock-free queue between exactly two threads: one producer and one consumer.
//
// The producer writes a slot and then publishes it by advancing tail_ with release ordering; the consumer reads
// tail_ with acquire ordering, so it sees the slot's contents. The same holds in the other direction for head_.
// No locks, no compare-and-swap, no allocation after construction.
//
// Two details matter for speed:
//   - head_ and tail_ sit on separate 64-byte cache lines. Otherwise every write by one thread would take the
//     line away from the other ("false sharing").
//   - each side keeps a private copy of the other side's index and refreshes it only when the queue looks full
//     (or empty). Most operations then touch no shared cache line except the slot itself.
#pragma once
#include <atomic>
#include <bit>
#include <cstddef>
#include <memory>
#include <stdexcept>
#include <type_traits>

template <class T>
class SpscQueue {
    static_assert(std::is_trivially_copyable_v<T>, "slots are copied byte for byte");
public:
    explicit SpscQueue(std::size_t capacity) : mask_(capacity - 1), slots_(std::make_unique<T[]>(capacity)) {
        if (capacity < 2 || !std::has_single_bit(capacity)) throw std::invalid_argument("capacity must be a power of two");
    }
    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    // Producer only. Returns false if the queue is full.
    bool try_push(const T& value) {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - head_seen_ > mask_) {                  // looks full: look again at the real head
            head_seen_ = head_.load(std::memory_order_acquire);
            if (tail - head_seen_ > mask_) return false;
        }
        slots_[tail & mask_] = value;
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }
    // Consumer only. Returns false if the queue is empty.
    bool try_pop(T& value) {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_seen_) {                         // looks empty: look again at the real tail
            tail_seen_ = tail_.load(std::memory_order_acquire);
            if (head == tail_seen_) return false;
        }
        value = slots_[head & mask_];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }
    std::size_t capacity() const { return mask_ + 1; }

private:
    static constexpr std::size_t kLine = 64;
    const std::size_t mask_;
    const std::unique_ptr<T[]> slots_;
    alignas(kLine) std::atomic<std::size_t> head_{0};     // next slot to read; written by the consumer
    alignas(kLine) std::size_t tail_seen_ = 0;            // the consumer's copy of tail_
    alignas(kLine) std::atomic<std::size_t> tail_{0};     // next slot to write; written by the producer
    alignas(kLine) std::size_t head_seen_ = 0;            // the producer's copy of head_
};
