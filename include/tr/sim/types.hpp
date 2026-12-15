#pragma once
#include <string>
#include <vector>

#include "tr/common.hpp"

namespace tr {

enum class FillModel : uint8_t {
    // "Fill on touch": a resting order fills in full the moment the market
    // trades at, or quotes through, its price. No queue, no partial fills.
    // This is the optimistic model naive backtests use.
    Naive,
    // The order joins the back of the queue at its price level. It fills only
    // once every share ahead of it has traded or been cancelled, or when the
    // market trades through its price, or an incoming order crosses it.
    QueueAware,
};

struct SimConfig {
    FillModel fill_model = FillModel::QueueAware;

    // Strategy decision -> order reaches the matching engine. This lumps
    // together market-data delay, strategy compute and the wire.
    Timestamp order_latency_ns = 20'000;
    // Uniform extra delay in [0, jitter] drawn per order from a seeded RNG.
    Timestamp latency_jitter_ns = 0;
    // Matching engine -> strategy learns of an ack / fill / cancel.
    Timestamp ack_latency_ns = 20'000;

    // Fees in $0.0001 per share. Positive rebate = we are paid to provide.
    int64_t maker_rebate = 20;   // $0.0020/share
    int64_t taker_fee = 30;      // $0.0030/share

    // NASDAQ gives displayed orders priority over non-displayed ones at the
    // same price, so a hidden execution ('P') at our price implies the
    // displayed queue, including us, was exhausted. Off by default because
    // midpoint/peg executions make the side and price of 'P' messages an
    // unreliable signal of where the aggressor went.
    bool hidden_trades_fill = false;

    uint64_t seed = 42;

    // Symbols the strategy trades and receives book updates for.
    std::vector<std::string> symbols;
    // Build books for every symbol in the file, not only `symbols`.
    bool build_all_books = false;

    // Optional GBDT model evaluated on every update of a subscribed book.
    std::string model_path;

    // Markout horizons for adverse-selection measurement (ns after each fill).
    std::vector<Timestamp> markout_ns = {1'000'000, 100'000'000, 1'000'000'000};

    // Hash every top-of-book change of subscribed books into the digest.
    bool book_digest = true;

    // Stop after this market timestamp (0 = no limit).
    Timestamp end_time_ns = 0;
};

enum class Liquidity : uint8_t { Maker, Taker };

struct FillReport {
    uint64_t order_id;
    BookId book;
    Side side;
    Price price;
    Qty qty;
    Qty leaves;
    Liquidity liquidity;
    Timestamp exchange_time;
};

enum class OrderStatus : uint8_t { PendingNew, Live, PendingCancel, Filled, Cancelled };

}  // namespace tr
