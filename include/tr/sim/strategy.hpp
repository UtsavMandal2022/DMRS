#pragma once
// What a strategy sees and can do. A strategy only ever learns about its
// orders through delayed notifications, exactly as it would in production; it
// cannot peek at the exchange's internal state (queue position, true fills).
#include <string_view>

#include "tr/book/order_book.hpp"
#include "tr/sim/types.hpp"

namespace tr {

class Context {
public:
    virtual ~Context() = default;
    virtual Timestamp now() const = 0;
    // Limit order. Returns a client order id. The order reaches the exchange
    // after the configured order latency.
    virtual uint64_t send_order(BookId book, Side side, Price price, Qty qty) = 0;
    virtual void cancel_order(uint64_t id) = 0;
    virtual const OrderBook* book(BookId book) const = 0;
    virtual BookId book_id(std::string_view symbol) const = 0;  // 0xFFFF if unknown
    // Position as known to the strategy (from fill notifications received so far).
    virtual int64_t position(BookId book) const = 0;
    // Latest model prediction for this book (NaN if no model / undefined).
    virtual float signal(BookId book) const = 0;
};

class Strategy {
public:
    virtual ~Strategy() = default;
    virtual void on_start(Context&) {}
    // Called after every message that changed a subscribed book.
    virtual void on_book(Context&, BookId) {}
    virtual void on_ack(Context&, uint64_t /*order_id*/) {}
    virtual void on_fill(Context&, const FillReport&) {}
    virtual void on_cancel(Context&, uint64_t /*order_id*/, Qty /*cancelled*/) {}
    virtual void on_cancel_reject(Context&, uint64_t /*order_id*/) {}
    virtual void on_end(Context&) {}
};

}  // namespace tr
