// Order id -> pool slot, as an open-addressing hash table (linear probing, Robin Hood ordering).
//
// All entries sit in one array, so there is no allocation per order. The hash is simply the low bits of
// the id: exchanges hand out ids in sequence, so orders that arrive together sit together in the cache.
// Scrambling the ids instead was measurably slower. The price is that ids sharing their low bits collide,
// which stays correct but slows down, so ids should be roughly sequential.
#pragma once
#include "types.hpp"
#include <bit>
#include <cstddef>
#include <unordered_map>
#include <utility>
#include <vector>

class FlatIndex {
public:
    static constexpr std::uint32_t kNil = 0xFFFFFFFFu;    // "not found"; also marks an empty slot

    explicit FlatIndex(std::size_t expected = 16) { reset(std::bit_ceil(expected * 2 + 2)); }

    std::uint32_t find(Id id) const { return slots_[locate(id)].value_if(id); }

    // The caller must know that id is absent.
    void insert(Id id, std::uint32_t value) {
        if ((size_ + 1) * 2 > slots_.size()) grow();      // stay at most half full
        place({id, value});
        ++size_;
    }
    void erase(Id id) {
        std::size_t hole = locate(id);
        if (slots_[hole].value_if(id) == kNil) return;
        // Shift the entries behind back by one. Stop at an empty slot or an entry already in its home slot.
        for (std::size_t i = next(hole); slots_[i].value != kNil && distance(i) > 0; i = next(i)) {
            slots_[hole] = slots_[i];
            hole = i;
        }
        slots_[hole].value = kNil;
        --size_;
    }
    std::size_t size() const { return size_; }

private:
    struct Slot {
        Id key = 0;
        std::uint32_t value = kNil;
        std::uint32_t value_if(Id id) const { return key == id ? value : kNil; }
    };
    std::vector<Slot> slots_;
    std::size_t mask_ = 0, size_ = 0;

    std::size_t home(Id id) const { return static_cast<std::size_t>(id) & mask_; }
    std::size_t next(std::size_t i) const { return (i + 1) & mask_; }
    std::size_t distance(std::size_t i) const { return (i - home(slots_[i].key)) & mask_; }   // from its home slot

    // The slot holding id, or the slot where the search can stop because id is absent. Entries are kept in
    // order of home slot, so meeting one closer to home than we are now means id is not further on.
    std::size_t locate(Id id) const {
        std::size_t i = home(id);
        for (std::size_t d = 0; slots_[i].value != kNil && slots_[i].key != id && distance(i) >= d; ++d) i = next(i);
        return i;
    }
    void place(Slot s) {
        std::size_t i = home(s.key);
        for (std::size_t d = 0; slots_[i].value != kNil; ++d, i = next(i))
            if (distance(i) < d) { const std::size_t taken = distance(i); std::swap(s, slots_[i]); d = taken; }
        slots_[i] = s;
    }
    void reset(std::size_t capacity) { slots_.assign(capacity, Slot{}); mask_ = capacity - 1; }
    void grow() {
        const std::vector<Slot> old = std::move(slots_);
        reset(old.size() * 2);
        for (const Slot& s : old) if (s.value != kNil) place(s);
    }
};

// The same interface over std::unordered_map, to measure how much FlatIndex contributes.
class StdIndex {
public:
    static constexpr std::uint32_t kNil = FlatIndex::kNil;
    explicit StdIndex(std::size_t expected = 16) { map_.reserve(expected); }
    std::uint32_t find(Id id) const { const auto it = map_.find(id); return it == map_.end() ? kNil : it->second; }
    void insert(Id id, std::uint32_t value) { map_.emplace(id, value); }
    void erase(Id id) { map_.erase(id); }
    std::size_t size() const { return map_.size(); }
private:
    std::unordered_map<Id, std::uint32_t> map_;
};
