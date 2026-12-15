#include "tr/book/book_manager.hpp"

#include <algorithm>

namespace tr {

BookManager::BookManager(size_t expected_orders)
    : map_([&] {
          size_t cap = 1024;
          while (cap < expected_orders * 2) cap <<= 1;
          return cap;
      }()) {
    orders_.reserve(expected_orders);
    free_orders_.reserve(expected_orders / 4);
}

void BookManager::add_symbol(BookId id, std::string_view symbol) {
    if (id >= books_.size()) {
        books_.resize(size_t(id) + 1);
        tracked_.resize(size_t(id) + 1, 0);
    }
    books_[id] = OrderBook(id, std::string(symbol));
    const bool track = track_filter_.empty() ||
        std::find(track_filter_.begin(), track_filter_.end(), symbol) != track_filter_.end();
    tracked_[id] = track ? 1 : 0;
}

void BookManager::track_only(const std::vector<std::string>& symbols) {
    track_filter_ = symbols;
    for (size_t i = 0; i < books_.size(); ++i) {
        const auto& s = books_[i].symbol();
        if (s.empty()) continue;
        tracked_[i] = symbols.empty() || std::find(symbols.begin(), symbols.end(), s) != symbols.end();
    }
}

const OrderBook* BookManager::find_symbol(std::string_view sym) const {
    for (const auto& b : books_)
        if (b.symbol() == sym) return &b;
    return nullptr;
}

uint32_t BookManager::alloc_order() {
    if (!free_orders_.empty()) {
        const uint32_t oi = free_orders_.back();
        free_orders_.pop_back();
        return oi;
    }
    orders_.emplace_back();
    return uint32_t(orders_.size() - 1);
}

void BookManager::unlink(OrderBook& b, uint32_t oi) {
    Order& o = orders_[oi];
    Level& l = b.levels_[o.level];
    if (o.prev != kNone) orders_[o.prev].next = o.next; else l.head = o.next;
    if (o.next != kNone) orders_[o.next].prev = o.prev; else l.tail = o.prev;
    l.qty -= o.qty;
    --l.count;
    --b.order_count_;
    if (l.count == 0) b.remove_level(o.side, o.level);
    map_.erase(o.ref);
    free_orders_.push_back(oi);
}

BookEvent BookManager::add(BookId bid, OrderRef ref, Side side, Qty qty, Price price) {
    if (!tracked(bid)) { ++stats_.skipped_untracked; return {}; }
    if (map_.find(ref) != kNone) { ++stats_.duplicate_ref; return {}; }
    OrderBook& b = books_[bid];
    const uint32_t oi = alloc_order();
    const uint32_t li = b.get_or_create_level(side, price);
    Level& l = b.levels_[li];
    orders_[oi] = Order{ref, seq_++, price, qty, li, l.tail, kNone, bid, side};
    if (l.tail != kNone) orders_[l.tail].next = oi; else l.head = oi;
    l.tail = oi;
    l.qty += qty;
    ++l.count;
    ++b.order_count_;
    map_.insert(ref, oi);
    ++stats_.adds;
    BookEvent ev;
    ev.kind = BookEvent::Add;
    ev.book = bid; ev.side = side; ev.price = price; ev.qty = qty; ev.seq = orders_[oi].seq;
    return ev;
}

BookEvent BookManager::execute(BookId bid, OrderRef ref, Qty qty, Price exec_price, bool with_price) {
    if (!tracked(bid)) { ++stats_.skipped_untracked; return {}; }
    const uint32_t oi = map_.find(ref);
    if (oi == kNone) { ++stats_.missing_ref; return {}; }
    Order& o = orders_[oi];
    OrderBook& b = books_[o.book];
    if (qty > o.qty) { ++stats_.overfill; qty = o.qty; }
    BookEvent ev;
    ev.kind = BookEvent::Exec;
    ev.book = o.book; ev.side = o.side; ev.price = o.price; ev.qty = qty; ev.seq = o.seq;
    ev.exec_price = with_price ? exec_price : o.price;
    ++stats_.execs;
    if (qty == o.qty) {
        ev.order_gone = true;
        unlink(b, oi);
    } else {
        o.qty -= qty;
        b.levels_[o.level].qty -= qty;
    }
    return ev;
}

BookEvent BookManager::cancel(BookId bid, OrderRef ref, Qty qty) {
    if (!tracked(bid)) { ++stats_.skipped_untracked; return {}; }
    const uint32_t oi = map_.find(ref);
    if (oi == kNone) { ++stats_.missing_ref; return {}; }
    Order& o = orders_[oi];
    OrderBook& b = books_[o.book];
    if (qty > o.qty) { ++stats_.overfill; qty = o.qty; }
    ++stats_.cancels;
    BookEvent ev;
    ev.book = o.book; ev.side = o.side; ev.price = o.price; ev.qty = qty; ev.seq = o.seq;
    if (qty == o.qty) {
        ev.kind = BookEvent::Remove;
        unlink(b, oi);
    } else {
        ev.kind = BookEvent::Reduce;
        o.qty -= qty;
        b.levels_[o.level].qty -= qty;
    }
    return ev;
}

BookEvent BookManager::remove(BookId bid, OrderRef ref) {
    if (!tracked(bid)) { ++stats_.skipped_untracked; return {}; }
    const uint32_t oi = map_.find(ref);
    if (oi == kNone) { ++stats_.missing_ref; return {}; }
    const Order o = orders_[oi];
    ++stats_.deletes;
    BookEvent ev;
    ev.kind = BookEvent::Remove;
    ev.book = o.book; ev.side = o.side; ev.price = o.price; ev.qty = o.qty; ev.seq = o.seq;
    unlink(books_[o.book], oi);
    return ev;
}

void BookManager::replace(BookId bid, OrderRef old_ref, OrderRef new_ref, Qty qty, Price price,
                          BookEvent& out_removed, BookEvent& out_added) {
    out_removed = {};
    out_added = {};
    if (!tracked(bid)) { ++stats_.skipped_untracked; return; }
    const uint32_t oi = map_.find(old_ref);
    if (oi == kNone) { ++stats_.missing_ref; return; }
    const Side side = orders_[oi].side;
    out_removed = remove(bid, old_ref);
    --stats_.deletes;
    ++stats_.replaces;
    out_added = add(bid, new_ref, side, qty, price);
    --stats_.adds;
}

}  // namespace tr
