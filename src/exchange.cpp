#include "tr/sim/exchange.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace tr {

namespace {

// Price at which an incoming order on the other side would trade with `o`.
bool crosses(const SimOrder& o, Price incoming) {
    return o.side == Side::Buy ? incoming <= o.price : incoming >= o.price;
}

// Our orders compete for the same aggressor shares: better price first, then
// earlier arrival. Callers pass at most a handful of orders.
void sort_by_priority(SimOrder** v, size_t n) {
    std::sort(v, v + n, [](const SimOrder* a, const SimOrder* b) {
        if (a->price != b->price) return better(a->side, a->price, b->price);
        return a->arrival_seq < b->arrival_seq;
    });
}

constexpr size_t kMaxCandidates = 64;

}  // namespace

SimExchange::SimExchange(const SimConfig& cfg, const BookManager& books, std::string* log)
    : cfg_(cfg), books_(books), log_(log) {}

const Position& SimExchange::position(BookId b) const {
    static const Position empty{};
    return b < positions_.size() ? positions_[b] : empty;
}

void SimExchange::log_line(Timestamp t, const char* fmt, ...) {
    if (!log_) return;
    char buf[256];
    int n = std::snprintf(buf, sizeof buf, "%llu ", static_cast<unsigned long long>(t));
    va_list ap;
    va_start(ap, fmt);
    n += std::vsnprintf(buf + n, sizeof buf - size_t(n), fmt, ap);
    va_end(ap);
    log_->append(buf, size_t(n));
    log_->push_back('\n');
}

SimOrder& SimExchange::create(uint64_t id, BookId book, Side side, Price price, Qty qty, Timestamp now,
                              Timestamp arrive) {
    if (orders_.size() <= id) orders_.resize(id + 1);
    if (resting_.size() <= book) resting_.resize(size_t(book) + 1);
    if (positions_.size() <= book) positions_.resize(size_t(book) + 1);
    orders_[id] = SimOrder{id, book, side, price, qty, qty, OrderStatus::PendingNew, 0, 0, now, arrive};
    const OrderBook* b = books_.book(book);
    log_line(now, "NEW %llu %s %c %u %u", static_cast<unsigned long long>(id),
             b ? b->symbol().c_str() : "?", side_char(side), price, qty);
    return orders_[id];
}

void SimExchange::fill(SimOrder& o, Price px, Qty q, Liquidity liq, Timestamp now,
                       std::vector<Notification>& out) {
    if (q == 0) return;
    q = std::min(q, o.leaves);
    o.leaves -= q;
    Position& p = positions_[o.book];
    const int64_t notional = int64_t(px) * int64_t(q);
    if (o.side == Side::Buy) { p.shares += q; p.cash -= notional; }
    else { p.shares -= q; p.cash += notional; }
    const int64_t fee = liq == Liquidity::Maker ? -cfg_.maker_rebate * int64_t(q) : cfg_.taker_fee * int64_t(q);
    p.cash -= fee;
    p.fees += fee;
    p.volume += q;
    if (liq == Liquidity::Maker) { ++p.maker_fills; p.maker_shares += q; }
    else { ++p.taker_fills; p.taker_shares += q; }
    fills_.push_back({now, o.book, o.side, px, q});
    if (o.leaves == 0) o.status = OrderStatus::Filled;
    log_line(now, "FILL %llu %u %u %c %u", static_cast<unsigned long long>(o.id), px, q,
             liq == Liquidity::Maker ? 'M' : 'T', o.leaves);
    out.push_back({Notification::Fill, o.id, px, q, o.leaves, liq, now});
}

// Queue-aware handling of an order that is marketable on arrival: trade against
// visible opposite liquidity at each price up to our limit. The historical book
// is not depleted (see limitations).
void SimExchange::take_liquidity(SimOrder& o, Timestamp now, std::vector<Notification>& out) {
    const OrderBook& b = *books_.book(o.book);
    const Side opp = opposite(o.side);
    for (size_t i = 0; i < b.level_count(opp) && o.leaves > 0; ++i) {
        const LevelView lv = b.level(opp, i);
        if (!crosses(o, lv.price)) break;
        fill(o, lv.price, Qty(std::min<uint64_t>(lv.qty, o.leaves)), Liquidity::Taker, now, out);
    }
}

void SimExchange::on_order_arrive(uint64_t id, Timestamp now, std::vector<Notification>& out) {
    SimOrder& o = orders_[id];
    if (o.status != OrderStatus::PendingNew) return;
    const OrderBook& b = *books_.book(o.book);
    o.status = OrderStatus::Live;
    o.arrive_time = now;
    out.push_back({Notification::Ack, o.id, o.price, 0, o.leaves, Liquidity::Maker, now});

    if (cfg_.fill_model == FillModel::Naive) {
        const Side opp = opposite(o.side);
        const bool marketable = b.level_count(opp) > 0 && crosses(o, b.level(opp, 0).price);
        log_line(now, "ACCEPT %llu 0", static_cast<unsigned long long>(id));
        if (marketable) fill(o, b.level(opp, 0).price, o.leaves, Liquidity::Taker, now, out);
    } else {
        take_liquidity(o, now, out);
        o.queue_ahead = b.qty_at(o.side, o.price);
        o.arrival_seq = books_.next_seq();
        log_line(now, "ACCEPT %llu %llu", static_cast<unsigned long long>(id),
                 static_cast<unsigned long long>(o.queue_ahead));
    }
    if (resting(o)) resting_[o.book].push_back(id);
}

void SimExchange::on_cancel_arrive(uint64_t id, Timestamp now, std::vector<Notification>& out) {
    SimOrder& o = orders_[id];
    if (!resting(o)) {
        // Too late: the order filled (or never arrived) before the cancel did.
        log_line(now, "CXLREJ %llu", static_cast<unsigned long long>(id));
        out.push_back({Notification::CancelReject, id, o.price, 0, o.leaves, Liquidity::Maker, now});
        return;
    }
    const Qty cancelled = o.leaves;
    o.leaves = 0;
    o.status = OrderStatus::Cancelled;
    log_line(now, "CXL %llu %u", static_cast<unsigned long long>(id), cancelled);
    out.push_back({Notification::Cancelled, id, o.price, cancelled, 0, Liquidity::Maker, now});
}

void SimExchange::naive_check(SimOrder& o, const OrderBook& b, Price trade_px, bool traded, Timestamp now,
                              std::vector<Notification>& out) {
    const Side opp = opposite(o.side);
    const bool quote_through = b.level_count(opp) > 0 && crosses(o, b.level(opp, 0).price);
    const bool trade_through = traded && crosses(o, trade_px);
    if (quote_through || trade_through) fill(o, o.price, o.leaves, Liquidity::Maker, now, out);
}

void SimExchange::on_book_event(const BookEvent& ev, Timestamp now, std::vector<Notification>& out) {
    if (ev.kind == BookEvent::None || ev.book >= resting_.size()) return;
    auto& ids = resting_[ev.book];
    if (ids.empty()) return;
    const OrderBook& b = *books_.book(ev.book);

    if (cfg_.fill_model == FillModel::Naive) {
        for (const uint64_t id : ids) {
            SimOrder& o = orders_[id];
            if (resting(o)) naive_check(o, b, ev.exec_price, ev.kind == BookEvent::Exec, now, out);
        }
    } else {
        // Orders that this event would trade with, competing for ev.qty shares.
        SimOrder* cand[kMaxCandidates];
        size_t nc = 0;
        for (const uint64_t id : ids) {
            SimOrder& o = orders_[id];
            if (!resting(o)) continue;
            switch (ev.kind) {
                case BookEvent::Add:
                    // A new opposite order priced through ours would have
                    // matched with us instead of resting.
                    if (ev.side != o.side && crosses(o, ev.price) && nc < kMaxCandidates) cand[nc++] = &o;
                    break;
                case BookEvent::Exec:
                    if (ev.side != o.side) break;
                    if (ev.price == o.price) {
                        if (ev.seq < o.arrival_seq) {
                            // An order ahead of us traded: we move up.
                            o.queue_ahead -= std::min<uint64_t>(ev.qty, o.queue_ahead);
                        } else if (nc < kMaxCandidates) {
                            // An order *behind* us traded: by price-time
                            // priority the aggressor reached us first.
                            cand[nc++] = &o;
                        }
                    } else if (better(o.side, o.price, ev.price) && nc < kMaxCandidates) {
                        // Market traded through our price.
                        cand[nc++] = &o;
                    }
                    break;
                case BookEvent::Reduce:
                case BookEvent::Remove:
                    if (ev.side == o.side && ev.price == o.price && ev.seq < o.arrival_seq)
                        o.queue_ahead -= std::min<uint64_t>(ev.qty, o.queue_ahead);
                    break;
                default:
                    break;
            }
        }
        if (nc > 0) {
            sort_by_priority(cand, nc);
            uint64_t budget = ev.qty;
            for (size_t i = 0; i < nc && budget > 0; ++i) {
                SimOrder& o = *cand[i];
                const Qty q = Qty(std::min<uint64_t>(budget, o.leaves));
                budget -= q;
                o.queue_ahead = 0;
                fill(o, o.price, q, Liquidity::Maker, now, out);
            }
        }
    }
    std::erase_if(ids, [&](uint64_t id) { return !resting(orders_[id]); });
}

void SimExchange::on_hidden_trade(BookId book, Side side, Price price, Qty qty, Timestamp now,
                                  std::vector<Notification>& out) {
    if (book >= resting_.size()) return;
    auto& ids = resting_[book];
    if (ids.empty()) return;
    const OrderBook& b = *books_.book(book);
    if (cfg_.fill_model == FillModel::Naive) {
        for (const uint64_t id : ids) {
            SimOrder& o = orders_[id];
            if (resting(o)) naive_check(o, b, price, true, now, out);
        }
    } else if (cfg_.hidden_trades_fill) {
        SimOrder* cand[kMaxCandidates];
        size_t nc = 0;
        for (const uint64_t id : ids) {
            SimOrder& o = orders_[id];
            if (resting(o) && o.side == side && (o.price == price || better(side, o.price, price)) &&
                nc < kMaxCandidates)
                cand[nc++] = &o;
        }
        sort_by_priority(cand, nc);
        uint64_t budget = qty;
        for (size_t i = 0; i < nc && budget > 0; ++i) {
            const Qty q = Qty(std::min<uint64_t>(budget, cand[i]->leaves));
            budget -= q;
            fill(*cand[i], cand[i]->price, q, Liquidity::Maker, now, out);
        }
    }
    std::erase_if(ids, [&](uint64_t id) { return !resting(orders_[id]); });
}

}  // namespace tr
