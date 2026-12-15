#pragma once
// Open-addressing hash map OrderRef -> uint32 slot, linear probing with
// backward-shift deletion (no tombstones, so probe lengths stay short over a
// full trading day of add/delete churn). Capacity is a power of two and is
// reserved up front; growth is possible but is not expected on the hot path.
#include <vector>

#include "tr/common.hpp"

namespace tr {

class OrderMap {
public:
    explicit OrderMap(size_t capacity_pow2 = 1u << 22) { rehash(capacity_pow2); }

    // Returns kNone if absent.
    uint32_t find(OrderRef key) const {
        size_t i = slot(key);
        while (true) {
            const Entry& e = table_[i];
            if (e.value == kNone) return kNone;
            if (e.key == key) return e.value;
            i = (i + 1) & mask_;
        }
    }

    // Inserts or overwrites.
    void insert(OrderRef key, uint32_t value) {
        if ((size_ + 1) * 2 > table_.size()) rehash(table_.size() * 2);
        size_t i = slot(key);
        while (table_[i].value != kNone && table_[i].key != key) i = (i + 1) & mask_;
        if (table_[i].value == kNone) ++size_;
        table_[i] = {key, value};
    }

    bool erase(OrderRef key) {
        size_t i = slot(key);
        while (true) {
            if (table_[i].value == kNone) return false;
            if (table_[i].key == key) break;
            i = (i + 1) & mask_;
        }
        // Backward-shift: pull later entries of the same cluster into the hole
        // if their home slot is at or before it (cyclically).
        size_t hole = i;
        size_t j = (i + 1) & mask_;
        while (table_[j].value != kNone) {
            const size_t home = slot(table_[j].key);
            const bool movable = ((j - home) & mask_) >= ((j - hole) & mask_);
            if (movable) {
                table_[hole] = table_[j];
                hole = j;
            }
            j = (j + 1) & mask_;
        }
        table_[hole].value = kNone;
        --size_;
        return true;
    }

    size_t size() const { return size_; }
    size_t capacity() const { return table_.size(); }

private:
    struct Entry {
        OrderRef key = 0;
        uint32_t value = kNone;
    };

    size_t slot(OrderRef key) const {
        // Fibonacci hashing: refs are near-sequential, this spreads them.
        return size_t((key * 0x9E3779B97F4A7C15ull) >> shift_);
    }

    void rehash(size_t cap) {
        std::vector<Entry> old;
        old.swap(table_);
        table_.assign(cap, Entry{});
        mask_ = cap - 1;
        shift_ = 64 - unsigned(__builtin_ctzll(cap));
        size_ = 0;
        for (const Entry& e : old)
            if (e.value != kNone) insert(e.key, e.value);
    }

    std::vector<Entry> table_;
    size_t mask_ = 0;
    unsigned shift_ = 0;
    size_t size_ = 0;
};

}  // namespace tr
