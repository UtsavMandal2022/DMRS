// Integrity check of a full ITCH day: build every book, then report anything
// that suggests the parser or the book is wrong, plus per-symbol activity.
//
//   tr_check --file data/01302019.NASDAQ_ITCH50 [--top 20]
//
// Crossed books are counted separately inside and outside regular hours:
// before the opening cross, NASDAQ books can legitimately be locked or crossed.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <vector>

#include "tr/book/book_manager.hpp"
#include "tr/itch/parser.hpp"
#include "tr/util/args.hpp"
#include "tr/util/mapped_file.hpp"

using namespace tr;

namespace {

struct SymStats {
    uint64_t msgs = 0, adds = 0, execs = 0, exec_shares = 0;
    uint64_t crossed_rth = 0, crossed_other = 0;
    uint64_t max_levels = 0;
    uint64_t crossed_rth_halted = 0;  // RTH crossed updates while state != 'T'
    char state = 'T';                 // last TradingAction state (H/P/Q/T)
};

struct Checker : itch::HandlerBase {
    BookManager books{1u << 24};
    std::vector<SymStats> sym;
    std::array<uint64_t, 256> type_count{};
    bool rth = false;               // between 'Q' (start of market hours) and 'M' (end)
    Timestamp last_ts = 0;
    uint64_t ts_backwards = 0;
    size_t peak_live = 0;
    uint64_t crossed_rth = 0, crossed_other = 0, crossed_rth_halted = 0;

    SymStats& s(BookId id) {
        if (id >= sym.size()) sym.resize(size_t(id) + 1);
        return sym[id];
    }
    void stamp(const itch::Header& h) {
        ++type_count[h.p[0]];
        const Timestamp t = h.timestamp();
        if (t < last_ts) ++ts_backwards;
        last_ts = t;
    }
    void after(BookId id) {
        SymStats& st = s(id);
        ++st.msgs;
        const OrderBook* b = books.book(id);
        if (!b) return;
        if (b->crossed()) {
            if (rth) {
                ++st.crossed_rth; ++crossed_rth;
                if (st.state != 'T') { ++st.crossed_rth_halted; ++crossed_rth_halted; }
            }
            else { ++st.crossed_other; ++crossed_other; }
        }
        const uint64_t lv = b->level_count(Side::Buy) + b->level_count(Side::Sell);
        if (lv > st.max_levels) st.max_levels = lv;
        if (books.live_orders() > peak_live) peak_live = books.live_orders();
    }

    void on_system_event(const itch::SystemEvent& m) {
        stamp(m);
        if (m.event_code() == 'Q') rth = true;
        if (m.event_code() == 'M') rth = false;
    }
    void on_stock_directory(const itch::StockDirectory& m) {
        stamp(m);
        books.add_symbol(m.locate(), m.stock());
        s(m.locate());
    }
    void on_add(const itch::AddOrder& m) {
        stamp(m);
        books.add(m.locate(), m.ref(), m.side(), m.shares(), m.price());
        ++s(m.locate()).adds;
        after(m.locate());
    }
    void on_executed(const itch::OrderExecuted& m) {
        stamp(m);
        books.execute(m.locate(), m.ref(), m.executed(), 0, false);
        ++s(m.locate()).execs;
        s(m.locate()).exec_shares += m.executed();
        after(m.locate());
    }
    void on_executed_with_price(const itch::OrderExecutedWithPrice& m) {
        stamp(m);
        books.execute(m.locate(), m.ref(), m.executed(), m.exec_price(), true);
        ++s(m.locate()).execs;
        s(m.locate()).exec_shares += m.executed();
        after(m.locate());
    }
    void on_cancel(const itch::OrderCancel& m) {
        stamp(m);
        books.cancel(m.locate(), m.ref(), m.cancelled());
        after(m.locate());
    }
    void on_delete(const itch::OrderDelete& m) {
        stamp(m);
        books.remove(m.locate(), m.ref());
        after(m.locate());
    }
    void on_replace(const itch::OrderReplace& m) {
        stamp(m);
        BookEvent a, b;
        books.replace(m.locate(), m.orig_ref(), m.new_ref(), m.shares(), m.price(), a, b);
        after(m.locate());
    }
    void on_trade(const itch::Trade& m) { stamp(m); }
    void on_cross_trade(const itch::CrossTrade& m) { stamp(m); }
    void on_broken_trade(const itch::BrokenTrade& m) { stamp(m); }
    void on_trading_action(const itch::TradingAction& m) {
        stamp(m);
        s(m.locate()).state = m.trading_state();
    }
    void on_other(const itch::Header& m) { stamp(m); }
};

}  // namespace

int main(int argc, char** argv) try {
    Args a(argc, argv);
    if (!a.has("file")) {
        std::fprintf(stderr, "usage: tr_check --file F [--top N]\n");
        return 2;
    }
    const size_t top = size_t(a.num("top", 20));
    MappedFile f(a.str("file"));
    Checker c;
    const auto t0 = std::chrono::steady_clock::now();
    const itch::ParseStats ps = itch::parse(f.data(), f.size(), c);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const BookStats& bs = c.books.stats();

    std::printf("file          %.2f GB, %llu messages in %.2f s (%.1f M msg/s)\n", double(f.size()) / 1e9,
                static_cast<unsigned long long>(ps.messages), secs, double(ps.messages) / secs / 1e6);
    std::printf("parse         unknown_type=%llu bad_length=%llu truncated=%d\n",
                static_cast<unsigned long long>(ps.unknown_type), static_cast<unsigned long long>(ps.bad_length),
                int(ps.truncated));
    std::printf("types        ");
    for (int t = 0; t < 256; ++t)
        if (c.type_count[t]) std::printf(" %c=%llu", t, static_cast<unsigned long long>(c.type_count[t]));
    std::printf("\n");
    std::printf("book          adds=%llu execs=%llu cancels=%llu deletes=%llu replaces=%llu\n",
                static_cast<unsigned long long>(bs.adds), static_cast<unsigned long long>(bs.execs),
                static_cast<unsigned long long>(bs.cancels), static_cast<unsigned long long>(bs.deletes),
                static_cast<unsigned long long>(bs.replaces));
    std::printf("integrity     missing_ref=%llu duplicate_ref=%llu overfill=%llu ts_backwards=%llu\n",
                static_cast<unsigned long long>(bs.missing_ref), static_cast<unsigned long long>(bs.duplicate_ref),
                static_cast<unsigned long long>(bs.overfill), static_cast<unsigned long long>(c.ts_backwards));
    std::printf("crossed       regular_hours=%llu (of which halted/paused/quoting=%llu) outside=%llu\n"
                "              (book updates that left a crossed book)\n",
                static_cast<unsigned long long>(c.crossed_rth), static_cast<unsigned long long>(c.crossed_rth_halted),
                static_cast<unsigned long long>(c.crossed_other));
    std::printf("orders        live_at_end=%zu peak_live=%zu\n", c.books.live_orders(), c.peak_live);

    std::vector<BookId> ids;
    for (BookId i = 0; i < c.sym.size(); ++i)
        if (c.sym[i].msgs) ids.push_back(i);
    std::printf("symbols       %zu with book updates\n\n", ids.size());
    std::sort(ids.begin(), ids.end(), [&](BookId x, BookId y) {
        return c.sym[x].msgs != c.sym[y].msgs ? c.sym[x].msgs > c.sym[y].msgs : x < y;
    });
    std::printf("%-8s %12s %10s %10s %14s %8s %8s %8s %8s\n", "symbol", "book msgs", "adds", "execs", "exec shares",
                "levels", "x-rth", "x-halt", "x-other");
    for (size_t i = 0; i < std::min(top, ids.size()); ++i) {
        const SymStats& st = c.sym[ids[i]];
        const OrderBook* b = c.books.book(ids[i]);
        std::printf("%-8.*s %12llu %10llu %10llu %14llu %8llu %8llu %8llu %8llu\n",
                    b ? int(b->symbol().size()) : 1, b ? b->symbol().data() : "?",
                    static_cast<unsigned long long>(st.msgs), static_cast<unsigned long long>(st.adds),
                    static_cast<unsigned long long>(st.execs), static_cast<unsigned long long>(st.exec_shares),
                    static_cast<unsigned long long>(st.max_levels), static_cast<unsigned long long>(st.crossed_rth),
                    static_cast<unsigned long long>(st.crossed_rth_halted),
                    static_cast<unsigned long long>(st.crossed_other));
    }
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
