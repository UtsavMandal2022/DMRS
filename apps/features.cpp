// tr_features: dump (features, label) rows for model training.
// Label = mid-price change in cents over the next `--horizon` book updates of
// the same symbol. Rows are sampled every `--every` updates.
//
//   tr_features --file day.itch --symbols A,B --horizon 50 --every 5 [--rth] --out feats.csv
#include <cstdio>
#include <vector>

#include "tr/book/book_manager.hpp"
#include "tr/itch/parser.hpp"
#include "tr/model/features.hpp"
#include "tr/util/args.hpp"
#include "tr/util/mapped_file.hpp"

using namespace tr;

namespace {
struct Row {
    FeatureVec x;
    double mid;
    Timestamp t;
    bool valid;
};

struct Dumper : itch::HandlerBase {
    BookManager books{1u << 21};
    std::vector<std::vector<Row>> rows;  // per book
    std::vector<FlowState> flow = std::vector<FlowState>(65536);

    void on_stock_directory(const itch::StockDirectory& m) { books.add_symbol(m.locate(), m.stock()); }
    Timestamp now = 0;
    void touched(BookId id) {
        if (!books.tracked(id)) return;
        if (rows.size() <= id) rows.resize(size_t(id) + 1);
        const OrderBook& b = *books.book(id);
        Row r{};
        r.valid = compute_features(b, flow[id], r.x);
        r.mid = r.valid ? 0.5 * double(b.best_bid() + b.best_ask()) : 0;
        r.t = now;
        rows[id].push_back(r);
    }
    void on_add(const itch::AddOrder& m) { now = m.timestamp(); books.add(m.locate(), m.ref(), m.side(), m.shares(), m.price()); touched(m.locate()); }
    void on_executed(const itch::OrderExecuted& m) { now = m.timestamp();
        auto ev = books.execute(m.locate(), m.ref(), m.executed(), 0, false);
        if (ev.kind == BookEvent::Exec) flow[ev.book].on_exec(ev.side, ev.qty);
        touched(m.locate());
    }
    void on_executed_with_price(const itch::OrderExecutedWithPrice& m) { now = m.timestamp();
        auto ev = books.execute(m.locate(), m.ref(), m.executed(), m.exec_price(), true);
        if (ev.kind == BookEvent::Exec) flow[ev.book].on_exec(ev.side, ev.qty);
        touched(m.locate());
    }
    void on_cancel(const itch::OrderCancel& m) { now = m.timestamp(); books.cancel(m.locate(), m.ref(), m.cancelled()); touched(m.locate()); }
    void on_delete(const itch::OrderDelete& m) { now = m.timestamp(); books.remove(m.locate(), m.ref()); touched(m.locate()); }
    void on_replace(const itch::OrderReplace& m) { now = m.timestamp();
        BookEvent a, b;
        books.replace(m.locate(), m.orig_ref(), m.new_ref(), m.shares(), m.price(), a, b);
        touched(m.locate());
    }
};
}  // namespace

int main(int argc, char** argv) try {
    Args a(argc, argv);
    const size_t horizon = size_t(a.num("horizon", 50));
    const size_t every = size_t(a.num("every", 5));
    // --rth: keep only rows whose features and label both fall in 09:30-16:00.
    constexpr Timestamp kMin = 60'000'000'000ull;
    const bool rth = a.has("rth");
    const Timestamp t0 = rth ? (9 * 60 + 30) * kMin : 0, t1 = rth ? 16 * 60 * kMin : ~Timestamp(0);
    Dumper d;
    d.books.track_only(a.list("symbols"));
    MappedFile f(a.str("file"));
    itch::parse(f.data(), f.size(), d);
    FILE* out = std::fopen(a.str("out", "features.csv").c_str(), "w");
    for (size_t i = 0; i < kNumFeatures; ++i) std::fprintf(out, "%s,", kFeatureNames[i]);
    std::fprintf(out, "label\n");
    size_t n = 0;
    for (const auto& rows : d.rows) {
        for (size_t i = 0; i + horizon < rows.size(); i += every) {
            const Row& r = rows[i];
            const Row& fut = rows[i + horizon];
            if (!r.valid || !fut.valid || r.t < t0 || fut.t >= t1) continue;
            for (float v : r.x) std::fprintf(out, "%.9g,", double(v));
            std::fprintf(out, "%.6f\n", (fut.mid - r.mid) * 0.01);
            ++n;
        }
    }
    std::fclose(out);
    std::printf("wrote %zu rows\n", n);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
