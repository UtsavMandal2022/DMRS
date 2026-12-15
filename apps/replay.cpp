// tr_replay: replay an ITCH file through the simulator with the reference
// market maker and print a summary (and optionally the event log / JSON).
//
//   tr_replay --file day.itch --symbols AAPL,MSFT --fill queue --latency-us 20
#include <cstdio>
#include <fstream>

#include "tr/sim/simulator.hpp"
#include "tr/strategies/market_maker.hpp"
#include "tr/util/args.hpp"

using namespace tr;

static void print_json(const RunResult& r, const SimConfig& cfg) {
    std::printf("{\"fill_model\":\"%s\",\"order_latency_ns\":%llu,\"messages\":%llu,\"orders\":%llu,"
                "\"cancels\":%llu,\"fills\":%llu,\"pnl\":%.4f,\"log_hash\":\"%s\",\"book_digest\":\"%s\"",
                cfg.fill_model == FillModel::Naive ? "naive" : "queue",
                static_cast<unsigned long long>(cfg.order_latency_ns),
                static_cast<unsigned long long>(r.parse.messages), static_cast<unsigned long long>(r.orders_sent),
                static_cast<unsigned long long>(r.cancels_sent), static_cast<unsigned long long>(r.fills),
                r.total_pnl, r.log_hash.c_str(), r.book_digest.c_str());
    uint64_t vol = 0, maker = 0;
    double fees = 0;
    for (const auto& b : r.books) { vol += b.position.volume; maker += b.position.maker_shares; fees += b.fees; }
    std::printf(",\"volume\":%llu,\"maker_shares\":%llu,\"fees\":%.4f,\"markouts\":[",
                static_cast<unsigned long long>(vol), static_cast<unsigned long long>(maker), fees);
    for (size_t i = 0; i < r.markouts.size(); ++i)
        std::printf("%s{\"horizon_ns\":%llu,\"total\":%.4f,\"per_share_cents\":%.5f}", i ? "," : "",
                    static_cast<unsigned long long>(r.markouts[i].horizon_ns), r.markouts[i].total,
                    r.markouts[i].per_share_cents);
    std::printf("]}\n");
}

int main(int argc, char** argv) try {
    Args a(argc, argv);
    if (!a.has("file")) {
        std::fprintf(stderr,
                     "usage: tr_replay --file F --symbols A,B [--fill naive|queue] [--latency-us N]\n"
                     "       [--ack-latency-us N] [--jitter-us N] [--qty N] [--max-pos N] [--model PATH]\n"
                     "       [--use-signal] [--threshold X] [--seed N] [--log OUT] [--json] [--hidden-fills]\n"
                     "       [--rth] [--all-books] [--end-min M]\n");
        return 2;
    }
    SimConfig cfg;
    cfg.symbols = a.list("symbols");
    cfg.fill_model = a.str("fill", "queue") == "naive" ? FillModel::Naive : FillModel::QueueAware;
    cfg.order_latency_ns = Timestamp(a.num("latency-us", 20) * 1000);
    cfg.ack_latency_ns = Timestamp(a.num("ack-latency-us", a.num("latency-us", 20)) * 1000);
    cfg.latency_jitter_ns = Timestamp(a.num("jitter-us", 0) * 1000);
    cfg.seed = uint64_t(a.num("seed", 42));
    cfg.model_path = a.str("model");
    cfg.hidden_trades_fill = a.has("hidden-fills");
    cfg.build_all_books = a.has("all-books");
    // --rth: quote 09:30-15:55, stop the replay (and mark positions) at 16:00.
    constexpr Timestamp kMin = 60'000'000'000ull;
    const bool rth = a.has("rth");
    cfg.end_time_ns = rth ? 16 * 60 * kMin : Timestamp(a.num("end-min", 0)) * kMin;

    MarketMakerParams mp;
    mp.quote_qty = Qty(a.num("qty", 100));
    mp.max_position = int64_t(a.num("max-pos", 1000));
    mp.use_signal = a.has("use-signal");
    mp.signal_threshold = float(a.num("threshold", mp.signal_threshold));
    if (rth) {
        mp.trade_start_ns = (9 * 60 + 30) * kMin;
        mp.trade_end_ns = (15 * 60 + 55) * kMin;
    }
    MarketMaker mm(mp);

    Simulator sim(cfg, &mm);
    const RunResult r = sim.run_file(a.str("file"));
    if (a.has("log")) {
        std::ofstream(a.str("log"), std::ios::binary) << sim.log();
    }
    if (a.has("json")) {
        print_json(r, cfg);
        return 0;
    }
    std::printf("messages     %llu (%.2f M msg/s, %.3f s)\n", static_cast<unsigned long long>(r.parse.messages),
                double(r.parse.messages) / r.wall_seconds / 1e6, r.wall_seconds);
    std::printf("book         adds=%llu execs=%llu cancels=%llu deletes=%llu replaces=%llu missing_ref=%llu\n",
                static_cast<unsigned long long>(r.book.adds), static_cast<unsigned long long>(r.book.execs),
                static_cast<unsigned long long>(r.book.cancels), static_cast<unsigned long long>(r.book.deletes),
                static_cast<unsigned long long>(r.book.replaces), static_cast<unsigned long long>(r.book.missing_ref));
    std::printf("strategy     orders=%llu cancels=%llu fills=%llu model_evals=%llu\n",
                static_cast<unsigned long long>(r.orders_sent), static_cast<unsigned long long>(r.cancels_sent),
                static_cast<unsigned long long>(r.fills), static_cast<unsigned long long>(r.model_evals));
    for (const auto& b : r.books)
        std::printf("  %-8s pos=%6lld vol=%9llu maker=%9llu taker=%7llu fees=%9.2f pnl=%10.2f\n", b.symbol.c_str(),
                    static_cast<long long>(b.position.shares), static_cast<unsigned long long>(b.position.volume),
                    static_cast<unsigned long long>(b.position.maker_shares),
                    static_cast<unsigned long long>(b.position.taker_shares), b.fees, b.pnl);
    std::printf("total pnl    $%.2f\n", r.total_pnl);
    for (const auto& m : r.markouts)
        std::printf("markout %6.0f ms: %+.4f c/share\n", double(m.horizon_ns) / 1e6, m.per_share_cents);
    std::printf("log hash     %s\nbook digest  %s\n", r.log_hash.c_str(), r.book_digest.c_str());
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
