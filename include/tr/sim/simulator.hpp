#pragma once
// The replay engine. It is the ITCH parser's handler: for every historical
// message it (1) releases simulated events (order arrivals, cancel arrivals,
// notifications) whose time has come, (2) applies the message to the book,
// (3) lets the simulated exchange react, (4) runs the model and the strategy.
//
// Determinism: simulated events are ordered by (time, insertion sequence);
// a simulated event and a market message with the same timestamp resolve
// market-first (conservative: the market moves before we can react). All
// randomness comes from a seeded portable RNG. Same input + same config =>
// byte-identical log.
#include <cmath>
#include <memory>
#include <queue>
#include <string>
#include <vector>

#include "tr/book/book_manager.hpp"
#include "tr/itch/parser.hpp"
#include "tr/model/features.hpp"
#include "tr/model/gbdt.hpp"
#include "tr/sim/exchange.hpp"
#include "tr/sim/strategy.hpp"
#include "tr/util/hash.hpp"
#include "tr/util/rng.hpp"

namespace tr {

struct BookResult {
    std::string symbol;
    Position position;
    double pnl = 0;           // $; marked to final mid, fees included
    double fees = 0;          // $; negative = net rebates
};

struct MarkoutResult {
    Timestamp horizon_ns;
    double total = 0;          // $ : sum over fills of side*(mid(t+h) - fill_px)*qty
    double per_share_cents = 0;
    uint64_t shares = 0;
};

struct RunResult {
    itch::ParseStats parse;
    BookStats book;
    uint64_t orders_sent = 0, cancels_sent = 0;
    uint64_t fills = 0;
    std::vector<BookResult> books;
    std::vector<MarkoutResult> markouts;
    double total_pnl = 0;
    std::string log_hash;      // FNV-1a of the event log
    std::string book_digest;   // FNV-1a of top-of-book changes of subscribed books
    uint64_t model_evals = 0;
    double wall_seconds = 0;
};

class Simulator : public itch::HandlerBase, public Context {
public:
    Simulator(SimConfig cfg, Strategy* strategy);
    ~Simulator() override;

    RunResult run_file(const std::string& path);
    RunResult run(const uint8_t* data, size_t size);
    const std::string& log() const { return log_; }
    const BookManager& books() const { return books_; }

    // --- Context ---
    Timestamp now() const override { return now_; }
    uint64_t send_order(BookId book, Side side, Price price, Qty qty) override;
    void cancel_order(uint64_t id) override;
    const OrderBook* book(BookId b) const override { return books_.book(b); }
    BookId book_id(std::string_view symbol) const override;
    int64_t position(BookId b) const override { return b < known_pos_.size() ? known_pos_[b] : 0; }
    float signal(BookId b) const override { return b < signal_.size() ? signal_[b] : std::nanf(""); }

    // --- ITCH handler ---
    void on_stock_directory(const itch::StockDirectory& m);
    void on_add(const itch::AddOrder& m);
    void on_executed(const itch::OrderExecuted& m);
    void on_executed_with_price(const itch::OrderExecutedWithPrice& m);
    void on_cancel(const itch::OrderCancel& m);
    void on_delete(const itch::OrderDelete& m);
    void on_replace(const itch::OrderReplace& m);
    void on_trade(const itch::Trade& m);
    void on_system_event(const itch::SystemEvent& m) { advance(m.timestamp()); }
    void on_trading_action(const itch::TradingAction& m) { advance(m.timestamp()); }
    void on_cross_trade(const itch::CrossTrade& m) { advance(m.timestamp()); }
    void on_broken_trade(const itch::BrokenTrade& m) { advance(m.timestamp()); }
    void on_other(const itch::Header& h) { advance(h.timestamp()); }
    bool keep_going() const { return !stopped_; }

private:
    struct Event {
        enum Type : uint8_t { OrderArrive, CancelArrive, Notify };
        Timestamp t;
        uint64_t seq;
        Type type;
        uint64_t id;
        Notification n;
    };
    struct EventLater {
        bool operator()(const Event& a, const Event& b) const {
            return a.t != b.t ? a.t > b.t : a.seq > b.seq;
        }
    };

    bool subscribed(BookId b) const { return b < subscribed_.size() && subscribed_[b]; }
    void advance(Timestamp t);
    void process(const Event& e);
    void on_book_event(const BookEvent& ev);
    void after_update(BookId b);
    void schedule_notifications();
    void deliver(const Notification& n);
    void evaluate_markouts(Timestamp upto, bool flush);
    void push(Event e);

    SimConfig cfg_;
    Strategy* strategy_;
    BookManager books_;
    std::string log_;
    SimExchange exchange_;
    Gbdt model_;
    bool has_model_ = false;
    Rng rng_;

    std::priority_queue<Event, std::vector<Event>, EventLater> events_;
    uint64_t event_seq_ = 0;
    std::vector<Notification> pending_;   // scratch: produced by the exchange, not yet scheduled

    Timestamp now_ = 0;
    bool started_ = false;
    bool stopped_ = false;
    uint64_t next_order_id_ = 0;
    uint64_t orders_sent_ = 0, cancels_sent_ = 0;

    std::vector<uint8_t> subscribed_;
    std::vector<int64_t> known_pos_;
    std::vector<float> signal_;
    std::vector<FlowState> flow_;
    struct Top { Price bid = 0, ask = 0; uint64_t bq = 0, aq = 0; };
    std::vector<Top> last_top_;
    Fnv1a digest_;
    uint64_t model_evals_ = 0;

    std::vector<size_t> markout_cursor_;
    std::vector<double> markout_sum_;
    std::vector<uint64_t> markout_shares_;
};

}  // namespace tr
