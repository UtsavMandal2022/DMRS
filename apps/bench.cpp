// tr_bench: single-core throughput and per-message latency, per component.
//
//   tr_bench --file day.itch [--model models/mid.gbdt] [--symbols A,B] [--repeat 3]
//
// Throughput passes run with no timing inside the loop. Latency passes time
// each message individually with the platform tick counter; the timer's own
// cost and resolution are printed alongside so the numbers can be judged.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

#include "tr/book/book_manager.hpp"
#include "tr/itch/parser.hpp"
#include "tr/model/features.hpp"
#include "tr/model/gbdt.hpp"
#include "tr/sim/simulator.hpp"
#include "tr/strategies/market_maker.hpp"
#include "tr/util/args.hpp"
#include "tr/util/histogram.hpp"
#include "tr/util/mapped_file.hpp"
#include "tr/util/timer.hpp"

using namespace tr;
using Clock = std::chrono::steady_clock;

namespace {

// Decodes every field the book needs, so the parse pass does real work.
struct DecodeOnly : itch::HandlerBase {
    uint64_t sink = 0;
    void on_add(const itch::AddOrder& m) { sink += m.ref() ^ m.shares() ^ m.price() ^ m.timestamp() ^ uint8_t(m.side()); }
    void on_executed(const itch::OrderExecuted& m) { sink += m.ref() ^ m.executed() ^ m.timestamp(); }
    void on_executed_with_price(const itch::OrderExecutedWithPrice& m) { sink += m.ref() ^ m.exec_price(); }
    void on_cancel(const itch::OrderCancel& m) { sink += m.ref() ^ m.cancelled(); }
    void on_delete(const itch::OrderDelete& m) { sink += m.ref() ^ m.timestamp(); }
    void on_replace(const itch::OrderReplace& m) { sink += m.orig_ref() ^ m.new_ref() ^ m.price(); }
    void on_trade(const itch::Trade& m) { sink += m.price(); }
    void on_other(const itch::Header& h) { sink += h.timestamp(); }
};

// Applies every message to the full-depth books of all symbols.
struct BookBuilder : itch::HandlerBase {
    BookManager books{1u << 22};
    BookId last = 0;
    bool changed = false;
    void on_stock_directory(const itch::StockDirectory& m) { books.add_symbol(m.locate(), m.stock()); }
    void on_add(const itch::AddOrder& m) {
        books.add(m.locate(), m.ref(), m.side(), m.shares(), m.price());
        last = m.locate(); changed = true;
    }
    void on_executed(const itch::OrderExecuted& m) {
        books.execute(m.locate(), m.ref(), m.executed(), 0, false);
        last = m.locate(); changed = true;
    }
    void on_executed_with_price(const itch::OrderExecutedWithPrice& m) {
        books.execute(m.locate(), m.ref(), m.executed(), m.exec_price(), true);
        last = m.locate(); changed = true;
    }
    void on_cancel(const itch::OrderCancel& m) {
        books.cancel(m.locate(), m.ref(), m.cancelled());
        last = m.locate(); changed = true;
    }
    void on_delete(const itch::OrderDelete& m) {
        books.remove(m.locate(), m.ref());
        last = m.locate(); changed = true;
    }
    void on_replace(const itch::OrderReplace& m) {
        BookEvent a, b;
        books.replace(m.locate(), m.orig_ref(), m.new_ref(), m.shares(), m.price(), a, b);
        last = m.locate(); changed = true;
    }
};

// Iterate framed messages; f(ptr, len) per message.
template <class F>
void for_each_message(const MappedFile& file, F&& f) {
    const uint8_t* d = file.data();
    size_t off = 0;
    while (off + 2 <= file.size()) {
        const size_t len = be16(d + off);
        if (len == 0 || off + 2 + len > file.size()) break;
        f(d + off + 2, len);
        off += 2 + len;
    }
}

struct Row {
    const char* name;
    Histogram h;
    double div = 1;  // samples are totals over `div` messages
};

void print_row(const Row& r, double tick_ns, double overhead_ticks) {
    auto ns = [&](double t) { return std::max(0.0, t - overhead_ticks) * tick_ns / r.div; };
    std::printf("| %-34s | %12llu | %8.1f | %8.1f | %8.1f | %8.1f | %9.1f |\n", r.name,
                static_cast<unsigned long long>(r.h.count()), ns(r.h.mean()), ns(r.h.quantile(0.5)),
                ns(r.h.quantile(0.99)), ns(r.h.quantile(0.999)), ns(double(r.h.max())));
}

void print_header() {
    std::printf("| component                          |      samples |     mean |      p50 |      p99 |    p99.9 |       max |\n");
    std::printf("|---|---:|---:|---:|---:|---:|---:|\n");
}

}  // namespace

int main(int argc, char** argv) try {
    Args a(argc, argv);
    const std::string path = a.str("file");
    if (path.empty()) { std::fprintf(stderr, "usage: tr_bench --file F [--model M] [--symbols A,B]\n"); return 2; }
    const int repeat = int(a.num("repeat", 3));
    MappedFile file(path);
    file.prefault();
    std::printf("input: %s (%.1f MB)\n\n", path.c_str(), double(file.size()) / 1e6);

    // ---------------- throughput (no per-message timing) ----------------
    double best_parse = 1e30, best_book = 1e30;
    uint64_t nmsg = 0;
    for (int i = 0; i < repeat; ++i) {
        DecodeOnly h;
        auto t0 = Clock::now();
        auto st = itch::parse(file.data(), file.size(), h);
        best_parse = std::min(best_parse, std::chrono::duration<double>(Clock::now() - t0).count());
        nmsg = st.messages;
        if (h.sink == 42) std::printf(" ");
    }
    size_t live_orders = 0, peak_book_count = 0;
    for (int i = 0; i < repeat; ++i) {
        BookBuilder h;
        auto t0 = Clock::now();
        itch::parse(file.data(), file.size(), h);
        best_book = std::min(best_book, std::chrono::duration<double>(Clock::now() - t0).count());
        live_orders = h.books.live_orders();
        peak_book_count = h.books.books().size();
    }
    // Full simulator: books for every symbol + market maker on the chosen ones.
    std::vector<std::string> syms = a.list("symbols");
    double best_sim = 1e30;
    RunResult sim_r;
    {
        BookBuilder probe;
        if (syms.empty()) {
            // Default: the first symbol in the file.
            itch::parse(file.data(), std::min<size_t>(file.size(), 1 << 20), probe);
            for (const auto& b : probe.books.books())
                if (b.registered()) { syms.push_back(b.symbol()); break; }
        }
    }
    for (int i = 0; i < repeat; ++i) {
        SimConfig cfg;
        cfg.symbols = syms;
        cfg.build_all_books = true;
        cfg.model_path = a.str("model");
        MarketMaker mm;
        Simulator sim(cfg, &mm);
        sim_r = sim.run(file.data(), file.size());
        best_sim = std::min(best_sim, sim_r.wall_seconds);
    }

    std::printf("## Throughput (single core, best of %d)\n\n", repeat);
    std::printf("| stage                                   | msgs/s (M) | ns/msg |\n|---|---:|---:|\n");
    std::printf("| parse + decode                          | %10.1f | %6.1f |\n", nmsg / best_parse / 1e6, best_parse * 1e9 / nmsg);
    std::printf("| parse + full-depth book, all symbols    | %10.1f | %6.1f |\n", nmsg / best_book / 1e6, best_book * 1e9 / nmsg);
    std::printf("| full simulator: all books + MM on %zu%s | %10.1f | %6.1f |\n", syms.size(),
                a.has("model") ? " + model" : "", nmsg / best_sim / 1e6, best_sim * 1e9 / nmsg);
    std::printf("\nmessages=%llu  books=%zu  live orders at end=%zu  sim fills=%llu\n\n",
                static_cast<unsigned long long>(nmsg), peak_book_count, live_orders,
                static_cast<unsigned long long>(sim_r.fills));

    // ---------------- per-message latency ----------------
    // Two views:
    //  (a) every message timed on its own: true per-message tails, but
    //      quantised to the counter's resolution;
    //  (b) windows of kWin consecutive operations timed together and divided
    //      by kWin: sub-tick precision, but tails are smoothed over the window.
    constexpr size_t kWin = 64;
    const double tick_ns = ns_per_tick();
    const double res_ns = resolution_ns();
    Histogram overhead;
    for (int i = 0; i < 1'000'000; ++i) {
        const uint64_t t0 = ticks();
        const uint64_t t1 = ticks();
        overhead.record(t1 - t0);
    }
    const double oh = overhead.quantile(0.5);

    Row parse_row{"parse + decode", {}};
    Row parse_win{"parse + decode (64-msg window)", {}, double(kWin)};
    {
        DecodeOnly h;
        itch::ParseStats st;
        for_each_message(file, [&](const uint8_t* p, size_t len) {
            const uint64_t t0 = ticks();
            itch::dispatch(p, len, h, st);
            parse_row.h.record(ticks() - t0);
        });
        const uint8_t* d = file.data();
        size_t off = 0;
        while (true) {
            size_t n = 0;
            const uint64_t t0 = ticks();
            for (; n < kWin && off + 2 <= file.size(); ++n) {
                const size_t len = be16(d + off);
                if (len == 0 || off + 2 + len > file.size()) break;
                itch::dispatch(d + off + 2, len, h, st);
                off += 2 + len;
            }
            const uint64_t t1 = ticks();
            if (n < kWin) break;
            parse_win.h.record(t1 - t0);
        }
    }

    Row book_row{"book update (A/F/E/C/X/D/U)", {}};
    Row book_win{"book update (64-msg window)", {}, double(kWin)};
    Row feat_row{"feature extraction", {}};
    Row model_row{"GBDT inference", {}};
    Row model_win{"GBDT inference (64-eval window)", {}, double(kWin)};
    std::vector<FeatureVec> inputs;
    {
        BookBuilder h;
        const bool has_model = a.has("model");
        std::vector<FlowState> flow(65536);
        itch::ParseStats st;
        // Pass 1: single-message timing of book update and features.
        for_each_message(file, [&](const uint8_t* p, size_t len) {
            const char t = char(p[0]);
            const bool book_msg = t == 'A' || t == 'F' || t == 'E' || t == 'C' || t == 'X' || t == 'D' || t == 'U';
            const uint64_t t0 = ticks();
            itch::dispatch(p, len, h, st);
            const uint64_t t1 = ticks();
            if (!book_msg) return;
            book_row.h.record(t1 - t0);
            if (!has_model) return;
            const OrderBook* b = h.books.book(h.last);
            if (!b) return;
            FeatureVec x;
            const uint64_t t2 = ticks();
            const bool ok = compute_features(*b, flow[h.last], x);
            const uint64_t t3 = ticks();
            if (!ok) return;
            feat_row.h.record(t3 - t2);
            if (inputs.size() < 4'000'000) inputs.push_back(x);
        });
    }
    {
        // Pass 2: book building, timed in windows of kWin book messages.
        BookBuilder h;
        itch::ParseStats st;
        const uint8_t* d = file.data();
        size_t off = 0;
        bool done = false;
        while (!done) {
            size_t n = 0;
            uint64_t t0 = ticks();
            while (n < kWin) {
                if (off + 2 > file.size()) { done = true; break; }
                const size_t len = be16(d + off);
                if (len == 0 || off + 2 + len > file.size()) { done = true; break; }
                const uint8_t* p = d + off + 2;
                const char t = char(p[0]);
                itch::dispatch(p, len, h, st);
                off += 2 + len;
                n += (t == 'A' || t == 'F' || t == 'E' || t == 'C' || t == 'X' || t == 'D' || t == 'U');
            }
            const uint64_t t1 = ticks();
            if (n == kWin) book_win.h.record(t1 - t0);
        }
    }
    if (a.has("model")) {
        // Inference on the real sequence of feature vectors seen in pass 1.
        const Gbdt model = Gbdt::load(a.str("model"));
        volatile float sink = 0;
        for (const auto& x : inputs) {
            const uint64_t t0 = ticks();
            sink = model.predict(x.data());
            model_row.h.record(ticks() - t0);
        }
        for (size_t i = 0; i + kWin <= inputs.size(); i += kWin) {
            float acc = 0;
            const uint64_t t0 = ticks();
            for (size_t j = 0; j < kWin; ++j) acc += model.predict(inputs[i + j].data());
            const uint64_t t1 = ticks();
            sink = acc;
            model_win.h.record(t1 - t0);
        }
        (void)sink;
        std::printf("model: %zu trees, %zu features\n\n", model.num_trees(), model.num_features());
    }

    std::printf("## Per-message latency (ns)\n\n");
    std::printf("Counter: %.3f ns/tick, real resolution %.1f ns, read overhead (p50) %.0f ticks "
                "(subtracted).\nSingle-message rows are quantised to the resolution; window rows divide a "
                "64-operation window by 64.\n\n", tick_ns, res_ns, oh);
    print_header();
    print_row(parse_row, tick_ns, oh);
    print_row(parse_win, tick_ns, oh);
    print_row(book_row, tick_ns, oh);
    print_row(book_win, tick_ns, oh);
    if (feat_row.h.count()) print_row(feat_row, tick_ns, oh);
    if (model_row.h.count()) print_row(model_row, tick_ns, oh);
    if (model_win.h.count()) print_row(model_win, tick_ns, oh);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
