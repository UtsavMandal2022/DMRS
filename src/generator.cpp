#include "tr/synth/generator.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <unordered_map>

#include "tr/itch/writer.hpp"
#include "tr/util/rng.hpp"

namespace tr::synth {

namespace {

constexpr Price kTick = 100;  // $0.01

struct Resting {
    OrderRef ref;
    Qty qty;
};

struct Sym {
    std::string name;
    BookId locate;
    int64_t fv;  // fair value in ticks
    std::map<int64_t, std::deque<Resting>, std::greater<>> bids;  // best (highest) first
    std::map<int64_t, std::deque<Resting>> asks;                  // best (lowest) first
};

struct LiveInfo {
    size_t pos;  // index into `live` vector
    uint32_t sym;
    Side side;
    int64_t tick;
};

class Gen {
public:
    Gen(const GenConfig& cfg, const std::function<void(const uint8_t*, size_t)>& sink)
        : cfg_(cfg), sink_(sink), rng_(cfg.seed) {}

    void run() {
        Timestamp ts = 3ull * 3600 * 1'000'000'000;  // 03:00 start of messages
        w_.system_event(ts, 'O');
        const auto names = symbol_names(cfg_.num_symbols);
        for (uint32_t i = 0; i < cfg_.num_symbols; ++i) {
            Sym s;
            s.name = names[i];
            s.locate = BookId(i + 1);
            s.fv = int64_t(2000 + rng_.below(18000));
            syms_.push_back(std::move(s));
            w_.stock_directory(ts += 1000, syms_.back().locate, syms_.back().name);
        }
        ts = 4ull * 3600 * 1'000'000'000;
        w_.system_event(ts, 'S');
        ts = 34'200ull * 1'000'000'000;  // 09:30:00
        w_.system_event(ts, 'Q');
        for (const auto& s : syms_) w_.trading_action(ts, s.locate, s.name, 'T');

        // Seed each book with a few levels so the open is two-sided.
        for (uint32_t i = 0; i < syms_.size(); ++i)
            for (int k = 0; k < 40; ++k) add_passive(i, ts += 1000);

        const double session_ns = 23'400.0 * 1e9;
        // Bursty arrivals, like a real feed: most messages follow the previous
        // one within tens of microseconds, the rest after a long quiet gap.
        // The mixture keeps the requested mean rate over the session.
        const double mean_dt = session_ns / double(cfg_.num_messages);
        const double burst_mean = std::min(cfg_.burst_gap_ns / 2.0, mean_dt / 2.0);
        const double gap_mean = (mean_dt - cfg_.burst_prob * burst_mean) / (1.0 - cfg_.burst_prob);
        while (messages_ < cfg_.num_messages) {
            if (rng_.chance(cfg_.burst_prob)) ts += 1 + rng_.below(uint64_t(2 * burst_mean));
            else ts += 1 + rng_.below(uint64_t(2 * gap_mean));
            step(uint32_t(rng_.below(syms_.size())), ts);
            flush(false);
        }
        ts = std::max<Timestamp>(ts, 57'600ull * 1'000'000'000);  // 16:00
        w_.system_event(ts, 'M');
        w_.system_event(ts + 1000, 'E');
        w_.system_event(ts + 2000, 'C');
        flush(true);
    }

private:
    void flush(bool force) {
        if (force || w_.buffer().size() > (1u << 20)) {
            sink_(w_.buffer().data(), w_.buffer().size());
            w_.clear();
        }
    }

    Qty random_qty() {
        static constexpr Qty lots[] = {100, 100, 100, 200, 200, 300, 500, 1000};
        if (rng_.chance(0.05)) return Qty(1 + rng_.below(99));  // odd lot
        return lots[rng_.below(8)];
    }

    void track(OrderRef ref, uint32_t si, Side side, int64_t tick) {
        info_[ref] = {live_.size(), si, side, tick};
        live_.push_back(ref);
    }
    void untrack(OrderRef ref) {
        auto it = info_.find(ref);
        const size_t pos = it->second.pos;
        const OrderRef last = live_.back();
        live_[pos] = last;
        info_[last].pos = pos;
        live_.pop_back();
        info_.erase(it);
    }

    // Execute an aggressor of `qty` on side `aggr` against the opposite book,
    // FIFO, at prices no worse than `limit_tick`. Returns the unfilled rest.
    template <class Book>
    Qty sweep(Sym& s, Book& book, Qty qty, int64_t limit_tick, bool buy, Timestamp ts) {
        while (qty > 0 && !book.empty()) {
            auto it = book.begin();
            const int64_t t = it->first;
            if (buy ? t > limit_tick : t < limit_tick) break;
            auto& q = it->second;
            while (qty > 0 && !q.empty()) {
                Resting& r = q.front();
                const Qty x = std::min(qty, r.qty);
                w_.executed(ts, s.locate, r.ref, x, ++match_);
                ++messages_;
                qty -= x;
                r.qty -= x;
                if (r.qty == 0) {
                    untrack(r.ref);
                    q.pop_front();
                }
            }
            if (q.empty()) book.erase(it);
        }
        return qty;
    }

    void place(uint32_t si, Side side, int64_t tick, Qty qty, Timestamp ts) {
        Sym& s = syms_[si];
        if (tick < 1) tick = 1;
        // Marketable limit: trade first, rest the remainder.
        if (side == Side::Buy && !s.asks.empty() && tick >= s.asks.begin()->first)
            qty = sweep(s, s.asks, qty, tick, true, ts);
        else if (side == Side::Sell && !s.bids.empty() && tick <= s.bids.begin()->first)
            qty = sweep(s, s.bids, qty, tick, false, ts);
        if (qty == 0) return;
        const OrderRef ref = next_ref_++;
        if (rng_.chance(0.1)) w_.add_mpid(ts, s.locate, ref, side, qty, s.name, Price(tick) * kTick, "SYNM");
        else w_.add(ts, s.locate, ref, side, qty, s.name, Price(tick) * kTick);
        ++messages_;
        if (side == Side::Buy) s.bids[tick].push_back({ref, qty});
        else s.asks[tick].push_back({ref, qty});
        track(ref, si, side, tick);
    }

    void add_passive(uint32_t si, Timestamp ts) {
        const Side side = rng_.chance(0.5) ? Side::Buy : Side::Sell;
        int64_t k = 1;
        while (k < 15 && rng_.chance(0.6)) ++k;
        const int64_t fv = syms_[si].fv;
        place(si, side, side == Side::Buy ? fv - k : fv + k, random_qty(), ts);
    }

    template <class Book>
    void remove_from(Book& book, int64_t tick, OrderRef ref, Qty* out_qty, bool erase) {
        auto lvl = book.find(tick);
        auto& q = lvl->second;
        for (auto it = q.begin(); it != q.end(); ++it) {
            if (it->ref != ref) continue;
            *out_qty = it->qty;
            if (erase) q.erase(it);
            break;
        }
        if (q.empty()) book.erase(lvl);
    }

    template <class Book>
    Resting* find_in(Book& book, int64_t tick, OrderRef ref) {
        for (auto& r : book.find(tick)->second)
            if (r.ref == ref) return &r;
        return nullptr;
    }

    void modify_random(Timestamp ts) {
        const OrderRef ref = live_[rng_.below(live_.size())];
        const LiveInfo li = info_[ref];
        Sym& s = syms_[li.sym];
        const double u = rng_.uniform();
        Resting* r = li.side == Side::Buy ? find_in(s.bids, li.tick, ref) : find_in(s.asks, li.tick, ref);
        if (u < 0.12 && r->qty > 1) {  // partial cancel keeps priority
            const Qty x = Qty(1 + rng_.below(r->qty - 1));
            w_.cancel(ts, s.locate, ref, x);
            ++messages_;
            r->qty -= x;
            return;
        }
        Qty qty = 0;
        if (li.side == Side::Buy) remove_from(s.bids, li.tick, ref, &qty, true);
        else remove_from(s.asks, li.tick, ref, &qty, true);
        untrack(ref);
        if (u < 0.24) {  // replace: re-price toward fair value, loses priority
            int64_t k = 1;
            while (k < 10 && rng_.chance(0.5)) ++k;
            int64_t tick = li.side == Side::Buy ? s.fv - k : s.fv + k;
            // Replace cannot cross; clamp behind the opposite touch.
            if (li.side == Side::Buy && !s.asks.empty()) tick = std::min(tick, s.asks.begin()->first - 1);
            if (li.side == Side::Sell && !s.bids.empty()) tick = std::max(tick, s.bids.begin()->first + 1);
            if (tick < 1) tick = 1;
            const OrderRef nref = next_ref_++;
            const Qty nq = random_qty();
            w_.replace(ts, s.locate, ref, nref, nq, Price(tick) * kTick);
            ++messages_;
            if (li.side == Side::Buy) s.bids[tick].push_back({nref, nq});
            else s.asks[tick].push_back({nref, nq});
            track(nref, li.sym, li.side, tick);
        } else {
            w_.del(ts, s.locate, ref);
            ++messages_;
        }
    }

    void step(uint32_t si, Timestamp ts) {
        Sym& s = syms_[si];
        if (rng_.chance(cfg_.fv_move_rate)) {
            const int64_t d = 1 + int64_t(rng_.below(uint64_t(std::max(1, cfg_.fv_jump_max))));
            s.fv += rng_.chance(0.5) ? d : -d;
        }
        if (s.fv < 5) s.fv = 5;

        // Informed takers pick off quotes that are stale versus fair value.
        if (!s.asks.empty() && s.asks.begin()->first <= s.fv && rng_.chance(cfg_.informed_rate)) {
            sweep(s, s.asks, Qty(100 + rng_.below(900)), s.fv, true, ts);
            return;
        }
        if (!s.bids.empty() && s.bids.begin()->first >= s.fv && rng_.chance(cfg_.informed_rate)) {
            sweep(s, s.bids, Qty(100 + rng_.below(900)), s.fv, false, ts);
            return;
        }

        const double u = rng_.uniform();
        if (u < cfg_.noise_take_rate) {
            const bool buy = rng_.chance(0.5);
            if (buy && !s.asks.empty()) sweep(s, s.asks, random_qty(), s.asks.begin()->first, true, ts);
            else if (!buy && !s.bids.empty()) sweep(s, s.bids, random_qty(), s.bids.begin()->first, false, ts);
        } else if (u < cfg_.noise_take_rate + 0.005) {
            // Execution against a non-displayed order near the mid.
            w_.trade(ts, s.locate, 0, Side::Buy, random_qty(), s.name, Price(s.fv) * kTick, ++match_);
            ++messages_;
        } else if (u < 0.52 || live_.size() < 30 * syms_.size()) {
            add_passive(si, ts);
        } else if (!live_.empty()) {
            modify_random(ts);
        }
    }

    const GenConfig& cfg_;
    const std::function<void(const uint8_t*, size_t)>& sink_;
    Rng rng_;
    itch::Writer w_;
    std::vector<Sym> syms_;
    std::vector<OrderRef> live_;
    std::unordered_map<OrderRef, LiveInfo> info_;
    OrderRef next_ref_ = 1000;
    uint64_t match_ = 0;
    uint64_t messages_ = 0;
};

}  // namespace

std::vector<std::string> symbol_names(uint32_t n) {
    std::vector<std::string> v;
    for (uint32_t i = 0; i < n; ++i) {
        std::string s = "SYN";
        uint32_t x = i;
        do { s.push_back(char('A' + x % 26)); x /= 26; } while (x > 0);
        v.push_back(s);
    }
    return v;
}

void generate(const GenConfig& cfg, const std::function<void(const uint8_t*, size_t)>& sink) {
    Gen g(cfg, sink);
    g.run();
}

std::vector<uint8_t> generate(const GenConfig& cfg) {
    std::vector<uint8_t> out;
    generate(cfg, [&](const uint8_t* p, size_t n) { out.insert(out.end(), p, p + n); });
    return out;
}

}  // namespace tr::synth
