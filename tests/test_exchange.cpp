// Fill-model semantics, driven end-to-end through the Simulator with
// hand-written ITCH streams.
#include "test.hpp"
#include "tr/itch/writer.hpp"
#include "tr/sim/simulator.hpp"

using namespace tr;

namespace {

constexpr Timestamp T0 = 34'200'000'000'000ull;

// Sends one order on the first book update at or after `send_at`, optionally
// cancels it on the first update at or after `cancel_at`.
struct Script : Strategy {
    Side side; Price px; Qty qty;
    Timestamp send_at, cancel_at;
    uint64_t id = ~0ull;
    bool sent = false, cancel_sent = false;
    std::vector<FillReport> fills;
    int cancels = 0, rejects = 0, acks = 0;
    Script(Side s, Price p, Qty q, Timestamp at, Timestamp cxl = 0)
        : side(s), px(p), qty(q), send_at(at), cancel_at(cxl) {}
    void on_book(Context& ctx, BookId b) override {
        if (!sent && ctx.now() >= send_at) { id = ctx.send_order(b, side, px, qty); sent = true; }
        if (sent && cancel_at && !cancel_sent && ctx.now() >= cancel_at) { ctx.cancel_order(id); cancel_sent = true; }
    }
    void on_ack(Context&, uint64_t) override { ++acks; }
    void on_fill(Context&, const FillReport& f) override { fills.push_back(f); }
    void on_cancel(Context&, uint64_t, Qty) override { ++cancels; }
    void on_cancel_reject(Context&, uint64_t) override { ++rejects; }
    Qty filled() const { Qty q = 0; for (auto& f : fills) q += f.qty; return q; }
};

SimConfig config(FillModel m, Timestamp lat = 10'000) {
    SimConfig c;
    c.fill_model = m;
    c.order_latency_ns = lat;
    c.ack_latency_ns = lat;
    c.symbols = {"X"};
    return c;
}

RunResult run(const itch::Writer& w, SimConfig cfg, Strategy& s) {
    Simulator sim(std::move(cfg), &s);
    return sim.run(w.buffer().data(), w.buffer().size());
}

// Book: 3 bids of 100 at $10.00 ahead of us, an ask at $10.01.
itch::Writer base() {
    itch::Writer w;
    w.stock_directory(T0 - 1000, 1, "X");
    w.add(T0, 1, 1, Side::Buy, 100, "X", 100'000);
    w.add(T0 + 1, 1, 2, Side::Buy, 100, "X", 100'000);
    w.add(T0 + 2, 1, 3, Side::Buy, 100, "X", 100'000);
    w.add(T0 + 3, 1, 4, Side::Sell, 100, "X", 100'100);
    return w;
}

}  // namespace

TEST(queue_waits_for_orders_ahead) {
    auto w = base();
    // Our buy 100 @ 10.00 is sent at T0+3 and arrives 10us later, behind 300.
    w.executed(T0 + 100'000, 1, 1, 100, 1);  // ahead: 300 -> 200
    w.cancel(T0 + 110'000, 1, 2, 100);       // ahead: 200 -> 100 (order 2 gone)
    w.add(T0 + 120'000, 1, 5, Side::Buy, 100, "X", 100'000);  // joins behind us
    w.executed(T0 + 130'000, 1, 3, 60, 2);   // ahead: 100 -> 40, no fill
    Script s(Side::Buy, 100'000, 100, T0 + 3);
    run(w, config(FillModel::QueueAware), s);
    CHECK_EQ(s.filled(), Qty(0));
    // The remaining 40 ahead trade, then the order behind us trades: by
    // price-time priority the aggressor reached us first.
    w.executed(T0 + 140'000, 1, 3, 40, 3);
    w.executed(T0 + 150'000, 1, 5, 70, 4);
    Script s2(Side::Buy, 100'000, 100, T0 + 3);
    run(w, config(FillModel::QueueAware), s2);
    CHECK_EQ(s2.filled(), Qty(70));
    CHECK(s2.fills.size() == 1 && s2.fills[0].liquidity == Liquidity::Maker);
}

TEST(naive_fills_on_touch) {
    auto w = base();
    w.executed(T0 + 100'000, 1, 1, 10, 1);  // any trade at our price
    Script s(Side::Buy, 100'000, 100, T0 + 3);
    run(w, config(FillModel::Naive), s);
    CHECK_EQ(s.filled(), Qty(100));
}

TEST(latency_orders_arrive_late) {
    auto w = base();
    // Three more bids join during our 50us flight: we queue behind 600, not 300.
    w.add(T0 + 10'000, 1, 5, Side::Buy, 100, "X", 100'000);
    w.add(T0 + 20'000, 1, 6, Side::Buy, 100, "X", 100'000);
    w.add(T0 + 30'000, 1, 7, Side::Buy, 100, "X", 100'000);
    w.executed(T0 + 100'000, 1, 1, 100, 1);
    w.executed(T0 + 100'001, 1, 2, 100, 2);
    w.executed(T0 + 100'002, 1, 3, 100, 3);
    w.executed(T0 + 100'003, 1, 5, 100, 4);
    Script fast(Side::Buy, 100'000, 100, T0 + 3);
    run(w, config(FillModel::QueueAware, 1'000), fast);
    CHECK_EQ(fast.filled(), Qty(100));   // arrived before 5,6,7 -> 5's exec hits us
    Script slow(Side::Buy, 100'000, 100, T0 + 3);
    run(w, config(FillModel::QueueAware, 50'000), slow);
    CHECK_EQ(slow.filled(), Qty(0));     // behind 5,6,7: still 200 ahead
}

TEST(trade_through_fills) {
    auto w = base();
    w.add(T0 + 50'000, 1, 9, Side::Buy, 100, "X", 99'900);
    w.del(T0 + 60'000, 1, 1);
    w.del(T0 + 60'001, 1, 2);
    w.del(T0 + 60'002, 1, 3);
    // Only our (simulated) order is left at 10.00; an execution at 9.99 means
    // the aggressor went through our price.
    w.executed(T0 + 70'000, 1, 9, 100, 1);
    Script s(Side::Buy, 100'000, 100, T0 + 3);
    run(w, config(FillModel::QueueAware), s);
    CHECK_EQ(s.filled(), Qty(100));
}

TEST(crossing_add_fills_resting_order) {
    auto w = base();
    w.del(T0 + 50'000, 1, 4);
    // A sell priced at our bid rests in the historical book; in reality it
    // would have matched our order.
    w.add(T0 + 60'000, 1, 8, Side::Sell, 30, "X", 100'000);
    Script s(Side::Sell, 100'050, 100, T0 + 3);  // unrelated
    Script buy(Side::Buy, 100'050, 100, T0 + 3);  // better than book bid: no queue
    run(w, config(FillModel::QueueAware), buy);
    CHECK_EQ(buy.filled(), Qty(30));
}

TEST(marketable_order_takes_liquidity) {
    auto w = base();
    w.add(T0 + 4, 1, 10, Side::Sell, 50, "X", 100'200);
    w.add(T0 + 100'000, 1, 11, Side::Buy, 1, "X", 99'000);  // just a later event
    Script s(Side::Buy, 100'200, 120, T0 + 4);
    run(w, config(FillModel::QueueAware), s);
    CHECK_EQ(s.filled(), Qty(120));
    CHECK(s.fills.size() == 2);
    CHECK_EQ(s.fills[0].price, Price(100'100));
    CHECK_EQ(s.fills[1].price, Price(100'200));
    CHECK(s.fills[0].liquidity == Liquidity::Taker);
}

TEST(cancel_races_fill) {
    auto w = base();
    w.del(T0 + 5, 1, 1); w.del(T0 + 6, 1, 2); w.del(T0 + 7, 1, 3);  // we will be alone at 10.00
    w.add(T0 + 30'000, 1, 12, Side::Buy, 100, "X", 100'000);       // behind us
    w.add(T0 + 40'000, 1, 13, Side::Buy, 1, "X", 90'000);          // trigger for cancel
    w.executed(T0 + 45'000, 1, 12, 100, 1);                         // before cancel lands
    Script s(Side::Buy, 100'000, 100, T0 + 7, T0 + 40'000);
    run(w, config(FillModel::QueueAware, 10'000), s);
    CHECK_EQ(s.filled(), Qty(100));
    CHECK_EQ(s.rejects, 1);
    CHECK_EQ(s.cancels, 0);
    // With a faster wire, the cancel lands first.
    Script f(Side::Buy, 100'000, 100, T0 + 7, T0 + 40'000);
    run(w, config(FillModel::QueueAware, 1'000), f);
    CHECK_EQ(f.filled(), Qty(0));
    CHECK_EQ(f.cancels, 1);
}
