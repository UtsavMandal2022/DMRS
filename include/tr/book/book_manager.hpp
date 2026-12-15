#pragma once
// Owns every symbol's OrderBook, the global order pool and the ref -> order
// map (ITCH order refs are unique across all symbols for the day).
//
// Each mutating call returns a BookEvent describing what happened to which
// order *before* the mutation was applied (price, side, queue sequence,
// shares affected). The simulated exchange consumes these to update queue
// position of simulated orders.
#include <string_view>
#include <vector>

#include "tr/book/order_book.hpp"
#include "tr/book/order_map.hpp"

namespace tr {

struct BookEvent {
    enum Kind : uint8_t { None, Add, Exec, Reduce, Remove };
    // Exec: shares traded against a resting order (it may still rest).
    // Reduce: shares cancelled from an order that still rests.
    // Remove: order left the book entirely (delete / full cancel / replace-out),
    //         `qty` is the shares it still had.
    Kind kind = None;
    BookId book = 0;
    Side side = Side::Buy;
    Price price = 0;        // resting price of the affected order
    Qty qty = 0;            // shares affected
    uint64_t seq = 0;       // queue sequence of the affected order
    Price exec_price = 0;   // Exec only: trade price (differs from `price` for 'C')
    bool order_gone = false;  // Exec only: order fully filled and removed
};

struct BookStats {
    uint64_t adds = 0, execs = 0, cancels = 0, deletes = 0, replaces = 0;
    uint64_t missing_ref = 0;     // referenced an order we do not have
    uint64_t duplicate_ref = 0;   // add with a ref already live
    uint64_t overfill = 0;        // exec/cancel larger than remaining shares
    uint64_t skipped_untracked = 0;
};

class BookManager {
public:
    explicit BookManager(size_t expected_orders = 1u << 21);

    // Register a symbol (from an ITCH 'R' Stock Directory message).
    void add_symbol(BookId id, std::string_view symbol);

    // Restrict book building to a set of symbols. Empty = track everything.
    void track_only(const std::vector<std::string>& symbols);
    bool tracked(BookId id) const { return id < tracked_.size() && tracked_[id]; }

    BookEvent add(BookId book, OrderRef ref, Side side, Qty qty, Price price);
    BookEvent execute(BookId book, OrderRef ref, Qty qty, Price exec_price, bool with_price);
    BookEvent cancel(BookId book, OrderRef ref, Qty qty);
    BookEvent remove(BookId book, OrderRef ref);
    // Replace = remove + add with a new ref; the new order loses time priority.
    void replace(BookId book, OrderRef old_ref, OrderRef new_ref, Qty qty, Price price,
                 BookEvent& out_removed, BookEvent& out_added);

    OrderBook* book(BookId id) { return id < books_.size() && books_[id].registered() ? &books_[id] : nullptr; }
    const OrderBook* book(BookId id) const {
        return id < books_.size() && books_[id].registered() ? &books_[id] : nullptr;
    }
    const OrderBook* find_symbol(std::string_view sym) const;
    const std::vector<OrderBook>& books() const { return books_; }
    const std::vector<Order>& order_pool() const { return orders_; }

    // The sequence number the next added order will receive. Anything already
    // in the book has a strictly smaller sequence.
    uint64_t next_seq() const { return seq_; }
    size_t live_orders() const { return map_.size(); }
    const BookStats& stats() const { return stats_; }

private:
    uint32_t alloc_order();
    void unlink(OrderBook& b, uint32_t oi);

    std::vector<OrderBook> books_;      // indexed by stock locate
    std::vector<uint8_t> tracked_;
    std::vector<std::string> track_filter_;
    std::vector<Order> orders_;
    std::vector<uint32_t> free_orders_;
    OrderMap map_;
    uint64_t seq_ = 1;
    BookStats stats_;
};

}  // namespace tr
