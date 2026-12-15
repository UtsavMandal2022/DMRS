#pragma once
// Full-depth (L3) order book: every resting order is kept, in FIFO order within
// its price level, exactly as the exchange holds it. This matters for the
// simulator: queue position is only knowable if we know which individual
// orders sit ahead of ours.
//
// Storage is index-based (uint32 into pools) instead of pointers: compact,
// relocatable, and cache friendly. Price levels on each side are kept in a
// sorted vector with the best price at the *back*: almost all activity happens
// near the touch, so lookups scan a handful of entries from the back and
// inserts shift only the few levels better than the new one.
#include <string>
#include <vector>

#include "tr/common.hpp"

namespace tr {

struct Order {
    OrderRef ref;
    uint64_t seq;      // global arrival sequence: lower = earlier = ahead in queue
    Price price;
    Qty qty;           // remaining visible shares
    uint32_t level;    // index into the owning book's level pool
    uint32_t prev, next;
    BookId book;
    Side side;
};

struct Level {
    Price price = 0;
    uint64_t qty = 0;    // total visible shares
    uint32_t count = 0;  // number of orders
    uint32_t head = kNone, tail = kNone;
};

struct LevelView {
    Price price;
    uint64_t qty;
    uint32_t count;
};

class BookManager;

class OrderBook {
public:
    OrderBook() = default;
    OrderBook(BookId id, std::string symbol) : id_(id), symbol_(std::move(symbol)), registered_(true) {}

    BookId id() const { return id_; }
    bool registered() const { return registered_; }
    const std::string& symbol() const { return symbol_; }

    bool has_bid() const { return !bids_.empty(); }
    bool has_ask() const { return !asks_.empty(); }
    Price best_bid() const { return bids_.empty() ? 0 : levels_[bids_.back()].price; }
    Price best_ask() const { return asks_.empty() ? 0 : levels_[asks_.back()].price; }
    uint64_t best_bid_qty() const { return bids_.empty() ? 0 : levels_[bids_.back()].qty; }
    uint64_t best_ask_qty() const { return asks_.empty() ? 0 : levels_[asks_.back()].qty; }
    bool crossed() const { return has_bid() && has_ask() && best_bid() >= best_ask(); }

    size_t level_count(Side s) const { return side_vec(s).size(); }

    // i = 0 is the best level.
    LevelView level(Side s, size_t i) const {
        const auto& v = side_vec(s);
        const Level& l = levels_[v[v.size() - 1 - i]];
        return {l.price, l.qty, l.count};
    }

    // Visible shares resting at `price` on side `s` (0 if no such level).
    uint64_t qty_at(Side s, Price price) const {
        const uint32_t li = find_level(s, price);
        return li == kNone ? 0 : levels_[li].qty;
    }

    // Shares on side `s` at prices strictly better than `price`.
    uint64_t qty_better_than(Side s, Price price) const {
        uint64_t total = 0;
        const auto& v = side_vec(s);
        for (size_t i = v.size(); i-- > 0;) {
            const Level& l = levels_[v[i]];
            if (!better(s, l.price, price)) break;
            total += l.qty;
        }
        return total;
    }

    // Iterate the orders of a level front-to-back (oldest first).
    template <class F>
    void for_each_order(Side s, Price price, const std::vector<Order>& pool, F&& f) const {
        const uint32_t li = find_level(s, price);
        if (li == kNone) return;
        for (uint32_t o = levels_[li].head; o != kNone; o = pool[o].next) f(pool[o]);
    }

    uint64_t order_count() const { return order_count_; }

private:
    friend class BookManager;

    std::vector<uint32_t>& side_vec(Side s) { return s == Side::Buy ? bids_ : asks_; }
    const std::vector<uint32_t>& side_vec(Side s) const { return s == Side::Buy ? bids_ : asks_; }

    uint32_t find_level(Side s, Price price) const {
        const auto& v = side_vec(s);
        for (size_t i = v.size(); i-- > 0;) {
            const Level& l = levels_[v[i]];
            if (l.price == price) return v[i];
            // Sorted worst..best: once we pass a worse price, it is absent.
            if (better(s, price, l.price)) return kNone;
        }
        return kNone;
    }

    uint32_t get_or_create_level(Side s, Price price) {
        auto& v = side_vec(s);
        size_t i = v.size();
        while (i > 0) {
            const Level& l = levels_[v[i - 1]];
            if (l.price == price) return v[i - 1];
            if (better(s, price, l.price)) break;  // new level goes after this one
            --i;
        }
        uint32_t li;
        if (!free_levels_.empty()) {
            li = free_levels_.back();
            free_levels_.pop_back();
        } else {
            li = uint32_t(levels_.size());
            levels_.emplace_back();
        }
        levels_[li] = Level{price, 0, 0, kNone, kNone};
        v.insert(v.begin() + ptrdiff_t(i), li);
        return li;
    }

    void remove_level(Side s, uint32_t li) {
        auto& v = side_vec(s);
        for (size_t i = v.size(); i-- > 0;) {
            if (v[i] == li) {
                v.erase(v.begin() + ptrdiff_t(i));
                break;
            }
        }
        free_levels_.push_back(li);
    }

    BookId id_ = 0;
    std::string symbol_;
    std::vector<uint32_t> bids_, asks_;  // level indices, worst..best
    std::vector<Level> levels_;
    std::vector<uint32_t> free_levels_;
    uint64_t order_count_ = 0;
    bool registered_ = false;
};

}  // namespace tr
