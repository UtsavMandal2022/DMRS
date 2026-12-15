#include "tr/sim/simulator.hpp"

#include <algorithm>
#include <chrono>

#include "tr/util/mapped_file.hpp"

namespace tr {

Simulator::Simulator(SimConfig cfg, Strategy* strategy)
    : cfg_(std::move(cfg)),
      strategy_(strategy),
      books_(1u << 21),
      exchange_(cfg_, books_, &log_),
      rng_(cfg_.seed) {
    if (!cfg_.build_all_books) books_.track_only(cfg_.symbols);
    if (!cfg_.model_path.empty()) {
        model_ = Gbdt::load(cfg_.model_path);
        has_model_ = !model_.empty();
        if (has_model_ && model_.num_features() != kNumFeatures)
            throw std::runtime_error("model feature count does not match kNumFeatures");
    }
    markout_cursor_.assign(cfg_.markout_ns.size(), 0);
    markout_sum_.assign(cfg_.markout_ns.size(), 0.0);
    markout_shares_.assign(cfg_.markout_ns.size(), 0);
    log_.reserve(1 << 20);
}

Simulator::~Simulator() = default;

BookId Simulator::book_id(std::string_view symbol) const {
    const OrderBook* b = books_.find_symbol(symbol);
    return b ? b->id() : BookId(0xFFFF);
}

void Simulator::push(Event e) {
    e.seq = event_seq_++;
    events_.push(e);
}

uint64_t Simulator::send_order(BookId book, Side side, Price price, Qty qty) {
    if (!subscribed(book) || qty == 0 || price == 0) return ~0ull;
    const uint64_t id = next_order_id_++;
    const Timestamp jitter = cfg_.latency_jitter_ns ? rng_.below(cfg_.latency_jitter_ns + 1) : 0;
    const Timestamp arrive = now_ + cfg_.order_latency_ns + jitter;
    exchange_.create(id, book, side, price, qty, now_, arrive);
    push({arrive, 0, Event::OrderArrive, id, {}});
    ++orders_sent_;
    return id;
}

void Simulator::cancel_order(uint64_t id) {
    if (!exchange_.order(id)) return;
    const Timestamp jitter = cfg_.latency_jitter_ns ? rng_.below(cfg_.latency_jitter_ns + 1) : 0;
    push({now_ + cfg_.order_latency_ns + jitter, 0, Event::CancelArrive, id, {}});
    ++cancels_sent_;
}

void Simulator::schedule_notifications() {
    for (const Notification& n : pending_) push({n.exchange_time + cfg_.ack_latency_ns, 0, Event::Notify, n.order_id, n});
    pending_.clear();
}

void Simulator::deliver(const Notification& n) {
    if (!strategy_) return;
    switch (n.type) {
        case Notification::Ack: strategy_->on_ack(*this, n.order_id); break;
        case Notification::Fill: {
            const SimOrder& o = *exchange_.order(n.order_id);
            if (known_pos_.size() <= o.book) known_pos_.resize(size_t(o.book) + 1, 0);
            known_pos_[o.book] += o.side == Side::Buy ? int64_t(n.qty) : -int64_t(n.qty);
            const FillReport r{n.order_id, o.book, o.side, n.price, n.qty, n.leaves, n.liquidity, n.exchange_time};
            strategy_->on_fill(*this, r);
            break;
        }
        case Notification::Cancelled: strategy_->on_cancel(*this, n.order_id, n.qty); break;
        case Notification::CancelReject: strategy_->on_cancel_reject(*this, n.order_id); break;
    }
}

void Simulator::process(const Event& e) {
    now_ = e.t;
    switch (e.type) {
        case Event::OrderArrive: exchange_.on_order_arrive(e.id, now_, pending_); break;
        case Event::CancelArrive: exchange_.on_cancel_arrive(e.id, now_, pending_); break;
        case Event::Notify: deliver(e.n); break;
    }
    schedule_notifications();
}

void Simulator::evaluate_markouts(Timestamp upto, bool flush) {
    const auto& fills = exchange_.fills();
    for (size_t h = 0; h < cfg_.markout_ns.size(); ++h) {
        size_t& c = markout_cursor_[h];
        while (c < fills.size() && (flush || fills[c].time + cfg_.markout_ns[h] < upto)) {
            const FillRecord& f = fills[c];
            const OrderBook* b = books_.book(f.book);
            if (b && b->has_bid() && b->has_ask()) {
                const double mid = 0.5 * double(b->best_bid() + b->best_ask());
                const double sign = f.side == Side::Buy ? 1.0 : -1.0;
                markout_sum_[h] += sign * (mid - double(f.price)) * double(f.qty);
                markout_shares_[h] += f.qty;
            }
            ++c;
        }
    }
}

// Release every simulated event strictly before market time t. Events at
// exactly t wait until after the market message (market-first tie break).
void Simulator::advance(Timestamp t) {
    if (!started_) {
        started_ = true;
        now_ = t;
        if (strategy_) strategy_->on_start(*this);
    }
    if (cfg_.end_time_ns && t > cfg_.end_time_ns) {
        stopped_ = true;
        return;
    }
    if (!exchange_.fills().empty()) evaluate_markouts(t, false);
    while (!events_.empty() && events_.top().t < t) {
        const Event e = events_.top();
        events_.pop();
        process(e);
    }
    now_ = t;
}

void Simulator::on_book_event(const BookEvent& ev) {
    if (ev.kind == BookEvent::None || !subscribed(ev.book)) return;
    exchange_.on_book_event(ev, now_, pending_);
    schedule_notifications();
}

void Simulator::after_update(BookId b) {
    if (!subscribed(b)) return;
    const OrderBook& book = *books_.book(b);
    if (cfg_.book_digest) {
        Top cur{book.best_bid(), book.best_ask(), book.best_bid_qty(), book.best_ask_qty()};
        Top& last = last_top_[b];
        if (cur.bid != last.bid || cur.ask != last.ask || cur.bq != last.bq || cur.aq != last.aq) {
            last = cur;
            digest_.update_u64(now_);
            digest_.update_u64(b);
            digest_.update_u64(cur.bid);
            digest_.update_u64(cur.bq);
            digest_.update_u64(cur.ask);
            digest_.update_u64(cur.aq);
        }
    }
    if (has_model_) {
        FeatureVec x;
        if (compute_features(book, flow_[b], x)) {
            signal_[b] = model_.predict(x.data());
            ++model_evals_;
        } else {
            signal_[b] = std::nanf("");
        }
    }
    if (strategy_) strategy_->on_book(*this, b);
}

void Simulator::on_stock_directory(const itch::StockDirectory& m) {
    advance(m.timestamp());
    const BookId id = m.locate();
    books_.add_symbol(id, m.stock());
    const bool sub = std::find(cfg_.symbols.begin(), cfg_.symbols.end(), m.stock()) != cfg_.symbols.end();
    if (id >= subscribed_.size()) {
        const size_t n = size_t(id) + 1;
        subscribed_.resize(n, 0);
        known_pos_.resize(n, 0);
        signal_.resize(n, std::nanf(""));
        flow_.resize(n);
        last_top_.resize(n);
    }
    subscribed_[id] = sub;
}

void Simulator::on_add(const itch::AddOrder& m) {
    advance(m.timestamp());
    if (stopped_) return;
    on_book_event(books_.add(m.locate(), m.ref(), m.side(), m.shares(), m.price()));
    after_update(m.locate());
}

void Simulator::on_executed(const itch::OrderExecuted& m) {
    advance(m.timestamp());
    if (stopped_) return;
    const BookEvent ev = books_.execute(m.locate(), m.ref(), m.executed(), 0, false);
    if (ev.kind == BookEvent::Exec && subscribed(ev.book)) flow_[ev.book].on_exec(ev.side, ev.qty);
    on_book_event(ev);
    after_update(m.locate());
}

void Simulator::on_executed_with_price(const itch::OrderExecutedWithPrice& m) {
    advance(m.timestamp());
    if (stopped_) return;
    const BookEvent ev = books_.execute(m.locate(), m.ref(), m.executed(), m.exec_price(), true);
    if (ev.kind == BookEvent::Exec && subscribed(ev.book)) flow_[ev.book].on_exec(ev.side, ev.qty);
    on_book_event(ev);
    after_update(m.locate());
}

void Simulator::on_cancel(const itch::OrderCancel& m) {
    advance(m.timestamp());
    if (stopped_) return;
    on_book_event(books_.cancel(m.locate(), m.ref(), m.cancelled()));
    after_update(m.locate());
}

void Simulator::on_delete(const itch::OrderDelete& m) {
    advance(m.timestamp());
    if (stopped_) return;
    on_book_event(books_.remove(m.locate(), m.ref()));
    after_update(m.locate());
}

void Simulator::on_replace(const itch::OrderReplace& m) {
    advance(m.timestamp());
    if (stopped_) return;
    BookEvent removed, added;
    books_.replace(m.locate(), m.orig_ref(), m.new_ref(), m.shares(), m.price(), removed, added);
    on_book_event(removed);
    on_book_event(added);
    after_update(m.locate());
}

void Simulator::on_trade(const itch::Trade& m) {
    advance(m.timestamp());
    if (stopped_ || !subscribed(m.locate())) return;
    exchange_.on_hidden_trade(m.locate(), m.side(), m.price(), m.shares(), now_, pending_);
    schedule_notifications();
}

RunResult Simulator::run_file(const std::string& path) {
    MappedFile f(path);
    return run(f.data(), f.size());
}

RunResult Simulator::run(const uint8_t* data, size_t size) {
    const auto t0 = std::chrono::steady_clock::now();
    RunResult r;
    r.parse = itch::parse(data, size, *this);
    // Drain everything still in flight (orders, cancels, notifications) so the
    // strategy sees its final state, then mark to market.
    while (!events_.empty()) {
        const Event e = events_.top();
        events_.pop();
        process(e);
    }
    if (strategy_ && started_) strategy_->on_end(*this);
    evaluate_markouts(0, true);
    r.wall_seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    r.book = books_.stats();
    r.orders_sent = orders_sent_;
    r.cancels_sent = cancels_sent_;
    r.fills = exchange_.fills().size();
    r.model_evals = model_evals_;
    const auto& pos = exchange_.positions();
    for (size_t b = 0; b < pos.size(); ++b) {
        if (!subscribed(BookId(b))) continue;
        const OrderBook* book = books_.book(BookId(b));
        BookResult br;
        br.symbol = book->symbol();
        br.position = pos[b];
        double mark = 0;
        if (book->has_bid() && book->has_ask()) mark = 0.5 * double(book->best_bid() + book->best_ask());
        else if (book->has_bid()) mark = double(book->best_bid());
        else if (book->has_ask()) mark = double(book->best_ask());
        br.pnl = (double(pos[b].cash) + double(pos[b].shares) * mark) / kPriceScale;
        br.fees = double(pos[b].fees) / kPriceScale;
        r.total_pnl += br.pnl;
        r.books.push_back(std::move(br));
    }
    for (size_t h = 0; h < cfg_.markout_ns.size(); ++h) {
        MarkoutResult m;
        m.horizon_ns = cfg_.markout_ns[h];
        m.total = markout_sum_[h] / kPriceScale;
        m.shares = markout_shares_[h];
        m.per_share_cents = m.shares ? 100.0 * m.total / double(m.shares) : 0.0;
        r.markouts.push_back(m);
    }
    Fnv1a lh;
    lh.update(log_);
    r.log_hash = lh.hex();
    r.book_digest = digest_.hex();
    return r;
}

}  // namespace tr
