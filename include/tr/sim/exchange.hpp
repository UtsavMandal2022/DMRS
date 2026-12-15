#pragma once
// The simulated matching engine. It never modifies the historical book; it
// decides, from the stream of historical BookEvents, when and how much of each
// simulated order would have traded. See docs/fill_model.md for the rules and
// their justification.
#include <string>
#include <vector>

#include "tr/book/book_manager.hpp"
#include "tr/sim/types.hpp"

namespace tr {

struct SimOrder {
    uint64_t id;
    BookId book;
    Side side;
    Price price;
    Qty qty;
    Qty leaves;
    OrderStatus status;
    uint64_t queue_ahead;    // visible shares in front of us at our price
    uint64_t arrival_seq;    // book orders with seq < this were here before us
    Timestamp sent_time;
    Timestamp arrive_time;
};

// Message from the exchange to the strategy, delivered after ack latency.
struct Notification {
    enum Type : uint8_t { Ack, Fill, Cancelled, CancelReject };
    Type type;
    uint64_t order_id;
    Price price;
    Qty qty;          // Fill: shares filled; Cancelled: shares cancelled
    Qty leaves;
    Liquidity liquidity;
    Timestamp exchange_time;
};

struct Position {
    int64_t shares = 0;
    int64_t cash = 0;   // $0.0001 units; fees included
    int64_t fees = 0;   // net fees paid (negative = net rebates earned)
    uint64_t volume = 0;
    uint64_t maker_fills = 0, taker_fills = 0;
    uint64_t maker_shares = 0, taker_shares = 0;
};

struct FillRecord {  // for markouts
    Timestamp time;
    BookId book;
    Side side;
    Price price;
    Qty qty;
};

class SimExchange {
public:
    SimExchange(const SimConfig& cfg, const BookManager& books, std::string* log);

    // Strategy-side submission; the order is not yet at the exchange.
    SimOrder& create(uint64_t id, BookId book, Side side, Price price, Qty qty, Timestamp now,
                     Timestamp arrive);

    // Events at the matching engine. Generated notifications are appended to `out`.
    void on_order_arrive(uint64_t id, Timestamp now, std::vector<Notification>& out);
    void on_cancel_arrive(uint64_t id, Timestamp now, std::vector<Notification>& out);
    // Called after the historical book has applied `ev`.
    void on_book_event(const BookEvent& ev, Timestamp now, std::vector<Notification>& out);
    // Hidden ('P') execution in a subscribed book.
    void on_hidden_trade(BookId book, Side side, Price price, Qty qty, Timestamp now,
                         std::vector<Notification>& out);

    SimOrder* order(uint64_t id) { return id < orders_.size() ? &orders_[id] : nullptr; }
    const std::vector<SimOrder>& orders() const { return orders_; }
    const Position& position(BookId b) const;
    const std::vector<Position>& positions() const { return positions_; }
    const std::vector<FillRecord>& fills() const { return fills_; }

private:
    bool resting(const SimOrder& o) const {
        return o.status == OrderStatus::Live || o.status == OrderStatus::PendingCancel;
    }
    void fill(SimOrder& o, Price px, Qty q, Liquidity liq, Timestamp now, std::vector<Notification>& out);
    void take_liquidity(SimOrder& o, Timestamp now, std::vector<Notification>& out);
    void naive_check(SimOrder& o, const OrderBook& b, Price trade_px, bool traded, Timestamp now,
                     std::vector<Notification>& out);
    void log_line(Timestamp t, const char* fmt, ...);

    const SimConfig& cfg_;
    const BookManager& books_;
    std::string* log_;
    std::vector<SimOrder> orders_;               // indexed by id (ids are dense from 0)
    std::vector<std::vector<uint64_t>> resting_; // per book: ids of live orders
    std::vector<Position> positions_;
    std::vector<FillRecord> fills_;
};

}  // namespace tr
