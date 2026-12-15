#pragma once
// Reference strategy for the fidelity study: a minimal passive market maker.
//
// It joins the best bid and best ask with a fixed size, keeps at most one
// working order per side, re-quotes when the touch moves away from its order,
// and stops quoting the side that would grow its position beyond a limit.
// Optionally it uses the in-path model: if the predicted mid move is beyond a
// threshold it pulls the quote that would be adversely selected.
//
// It deliberately has no edge of its own. The point is to show how much the
// *fill model* alone changes its apparent profitability.
#include <cmath>
#include <vector>

#include "tr/sim/strategy.hpp"

namespace tr {

struct MarketMakerParams {
    Qty quote_qty = 100;
    int64_t max_position = 1000;
    bool use_signal = false;
    float signal_threshold = 0.25f;  // cents of predicted mid move
    // Quote only while trade_start_ns <= now < trade_end_ns (ITCH time, ns
    // since midnight). Outside the window working quotes are cancelled.
    Timestamp trade_start_ns = 0;
    Timestamp trade_end_ns = ~Timestamp(0);
};

class MarketMaker : public Strategy {
public:
    explicit MarketMaker(MarketMakerParams p = {}) : p_(p) {}

    void on_book(Context& ctx, BookId b) override {
        if (b >= state_.size()) state_.resize(size_t(b) + 1);
        const OrderBook* book = ctx.book(b);
        if (!book->has_bid() || !book->has_ask()) return;
        const int64_t pos = ctx.position(b);
        const float sig = ctx.signal(b);
        const bool sig_ok = p_.use_signal && !std::isnan(sig);
        const bool in_window = ctx.now() >= p_.trade_start_ns && ctx.now() < p_.trade_end_ns;
        bool want_bid = in_window && pos + int64_t(p_.quote_qty) <= p_.max_position;
        bool want_ask = in_window && pos - int64_t(p_.quote_qty) >= -p_.max_position;
        if (sig_ok && sig < -p_.signal_threshold) want_bid = false;  // price expected to fall
        if (sig_ok && sig > p_.signal_threshold) want_ask = false;   // price expected to rise
        manage(ctx, b, state_[b].bid, Side::Buy, want_bid, book->best_bid());
        manage(ctx, b, state_[b].ask, Side::Sell, want_ask, book->best_ask());
    }

    void on_fill(Context&, const FillReport& f) override {
        Slot& s = slot(f.book, f.side);
        if (s.id == f.order_id && f.leaves == 0) s = Slot{};
    }
    void on_cancel(Context&, uint64_t id, Qty) override { clear(id); }
    void on_cancel_reject(Context&, uint64_t id) override { clear(id); }

private:
    struct Slot {
        uint64_t id = ~0ull;
        Price price = 0;
        bool cancelling = false;
        bool active() const { return id != ~0ull; }
    };
    struct BookState {
        Slot bid, ask;
    };

    Slot& slot(BookId b, Side s) { return s == Side::Buy ? state_[b].bid : state_[b].ask; }

    void clear(uint64_t id) {
        for (auto& st : state_) {
            if (st.bid.id == id) st.bid = Slot{};
            if (st.ask.id == id) st.ask = Slot{};
        }
    }

    void manage(Context& ctx, BookId b, Slot& s, Side side, bool want, Price touch) {
        if (s.active()) {
            if (s.cancelling) return;  // wait for the exchange to confirm
            if (!want || s.price != touch) {
                ctx.cancel_order(s.id);
                s.cancelling = true;
            }
            return;
        }
        if (!want) return;
        const uint64_t id = ctx.send_order(b, side, touch, p_.quote_qty);
        if (id != ~0ull) s = Slot{id, touch, false};
    }

    MarketMakerParams p_;
    std::vector<BookState> state_;
};

}  // namespace tr
