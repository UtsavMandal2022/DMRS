// Python API. Strategies subclass tickreplay.Strategy and override any of the
// callbacks; the simulator calls back into Python on every book update of a
// subscribed symbol, so Python strategies run at Python speed (see README).
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include "tr/sim/simulator.hpp"
#include "tr/strategies/market_maker.hpp"
#include "tr/synth/generator.hpp"

namespace py = pybind11;
using namespace tr;

namespace {

class PyStrategy : public Strategy {
public:
    using Strategy::Strategy;
    void on_start(Context& c) override { call("on_start", c); }
    void on_book(Context& c, BookId b) override { call("on_book", c, b); }
    void on_ack(Context& c, uint64_t id) override { call("on_ack", c, id); }
    void on_fill(Context& c, const FillReport& f) override { call("on_fill", c, f); }
    void on_cancel(Context& c, uint64_t id, Qty q) override { call("on_cancel", c, id, q); }
    void on_cancel_reject(Context& c, uint64_t id) override { call("on_cancel_reject", c, id); }
    void on_end(Context& c) override { call("on_end", c); }

private:
    // The Context is owned by the running Simulator: hand Python a non-owning
    // reference rather than letting pybind11 try to copy it.
    template <class... A>
    void call(const char* name, Context& c, A&&... args) {
        py::gil_scoped_acquire gil;
        py::function f = py::get_override(static_cast<const Strategy*>(this), name);
        if (f) f(py::cast(&c, py::return_value_policy::reference), std::forward<A>(args)...);
    }
};

py::dict result_to_dict(const RunResult& r) {
    py::dict d;
    d["messages"] = r.parse.messages;
    d["orders_sent"] = r.orders_sent;
    d["cancels_sent"] = r.cancels_sent;
    d["fills"] = r.fills;
    d["total_pnl"] = r.total_pnl;
    d["log_hash"] = r.log_hash;
    d["book_digest"] = r.book_digest;
    d["model_evals"] = r.model_evals;
    d["wall_seconds"] = r.wall_seconds;
    py::list books;
    for (const auto& b : r.books) {
        py::dict x;
        x["symbol"] = b.symbol;
        x["position"] = b.position.shares;
        x["volume"] = b.position.volume;
        x["maker_shares"] = b.position.maker_shares;
        x["taker_shares"] = b.position.taker_shares;
        x["pnl"] = b.pnl;
        x["fees"] = b.fees;
        books.append(x);
    }
    d["books"] = books;
    py::list mk;
    for (const auto& m : r.markouts) {
        py::dict x;
        x["horizon_ns"] = m.horizon_ns;
        x["per_share_cents"] = m.per_share_cents;
        x["shares"] = m.shares;
        x["total"] = m.total;
        mk.append(x);
    }
    d["markouts"] = mk;
    return d;
}

}  // namespace

PYBIND11_MODULE(tickreplay, m) {
    m.doc() = "Deterministic NASDAQ ITCH 5.0 replay simulator";
    m.attr("PRICE_SCALE") = kPriceScale;

    py::enum_<Side>(m, "Side").value("Buy", Side::Buy).value("Sell", Side::Sell);
    py::enum_<FillModel>(m, "FillModel")
        .value("Naive", FillModel::Naive)
        .value("QueueAware", FillModel::QueueAware);
    py::enum_<Liquidity>(m, "Liquidity").value("Maker", Liquidity::Maker).value("Taker", Liquidity::Taker);

    py::class_<SimConfig>(m, "SimConfig")
        .def(py::init<>())
        .def_readwrite("fill_model", &SimConfig::fill_model)
        .def_readwrite("order_latency_ns", &SimConfig::order_latency_ns)
        .def_readwrite("latency_jitter_ns", &SimConfig::latency_jitter_ns)
        .def_readwrite("ack_latency_ns", &SimConfig::ack_latency_ns)
        .def_readwrite("maker_rebate", &SimConfig::maker_rebate)
        .def_readwrite("taker_fee", &SimConfig::taker_fee)
        .def_readwrite("hidden_trades_fill", &SimConfig::hidden_trades_fill)
        .def_readwrite("seed", &SimConfig::seed)
        .def_readwrite("symbols", &SimConfig::symbols)
        .def_readwrite("build_all_books", &SimConfig::build_all_books)
        .def_readwrite("model_path", &SimConfig::model_path)
        .def_readwrite("markout_ns", &SimConfig::markout_ns)
        .def_readwrite("end_time_ns", &SimConfig::end_time_ns);

    py::class_<FillReport>(m, "FillReport")
        .def_readonly("order_id", &FillReport::order_id)
        .def_readonly("book", &FillReport::book)
        .def_readonly("side", &FillReport::side)
        .def_readonly("price", &FillReport::price)
        .def_readonly("qty", &FillReport::qty)
        .def_readonly("leaves", &FillReport::leaves)
        .def_readonly("liquidity", &FillReport::liquidity)
        .def_readonly("exchange_time", &FillReport::exchange_time);

    py::class_<LevelView>(m, "Level")
        .def_readonly("price", &LevelView::price)
        .def_readonly("qty", &LevelView::qty)
        .def_readonly("count", &LevelView::count);

    py::class_<OrderBook>(m, "OrderBook")
        .def_property_readonly("symbol", &OrderBook::symbol)
        .def_property_readonly("best_bid", &OrderBook::best_bid)
        .def_property_readonly("best_ask", &OrderBook::best_ask)
        .def_property_readonly("best_bid_qty", &OrderBook::best_bid_qty)
        .def_property_readonly("best_ask_qty", &OrderBook::best_ask_qty)
        .def_property_readonly("has_bid", &OrderBook::has_bid)
        .def_property_readonly("has_ask", &OrderBook::has_ask)
        .def("level_count", &OrderBook::level_count)
        .def("level", &OrderBook::level, py::arg("side"), py::arg("i") = 0)
        .def("qty_at", &OrderBook::qty_at);

    py::class_<Context>(m, "Context")
        .def("now", &Context::now)
        .def("send_order", &Context::send_order, py::arg("book"), py::arg("side"), py::arg("price"), py::arg("qty"))
        .def("cancel_order", &Context::cancel_order)
        .def("book", &Context::book, py::return_value_policy::reference)
        .def("book_id", &Context::book_id)
        .def("position", &Context::position)
        .def("signal", &Context::signal);

    py::class_<Strategy, PyStrategy>(m, "Strategy")
        .def(py::init<>())
        .def("on_start", &Strategy::on_start)
        .def("on_book", &Strategy::on_book)
        .def("on_ack", &Strategy::on_ack)
        .def("on_fill", &Strategy::on_fill)
        .def("on_cancel", &Strategy::on_cancel)
        .def("on_cancel_reject", &Strategy::on_cancel_reject)
        .def("on_end", &Strategy::on_end);

    py::class_<MarketMakerParams>(m, "MarketMakerParams")
        .def(py::init<>())
        .def_readwrite("quote_qty", &MarketMakerParams::quote_qty)
        .def_readwrite("max_position", &MarketMakerParams::max_position)
        .def_readwrite("use_signal", &MarketMakerParams::use_signal)
        .def_readwrite("signal_threshold", &MarketMakerParams::signal_threshold)
        .def_readwrite("trade_start_ns", &MarketMakerParams::trade_start_ns)
        .def_readwrite("trade_end_ns", &MarketMakerParams::trade_end_ns);
    py::class_<MarketMaker, Strategy>(m, "MarketMaker")
        .def(py::init<MarketMakerParams>(), py::arg("params") = MarketMakerParams{});

    py::class_<Gbdt>(m, "Gbdt")
        .def_static("load", &Gbdt::load)
        .def_static("from_string", &Gbdt::from_string)
        .def_property_readonly("num_trees", &Gbdt::num_trees)
        .def_property_readonly("num_features", &Gbdt::num_features)
        .def("predict", [](const Gbdt& g, const std::vector<float>& x) {
            if (x.size() != g.num_features()) throw std::invalid_argument("wrong feature count");
            return g.predict(x.data());
        });

    m.def(
        "run",
        [](const std::string& path, const SimConfig& cfg, Strategy& strat, bool return_log) {
            Simulator sim(cfg, &strat);
            RunResult r = sim.run_file(path);
            py::dict d = result_to_dict(r);
            if (return_log) d["log"] = py::bytes(sim.log());
            return d;
        },
        py::arg("path"), py::arg("config"), py::arg("strategy"), py::arg("return_log") = false,
        "Replay an ITCH 5.0 file with a strategy; returns a result dict.");

    m.def(
        "generate",
        [](const std::string& out, uint64_t messages, uint32_t symbols, uint64_t seed) {
            synth::GenConfig g;
            g.num_messages = messages;
            g.num_symbols = symbols;
            g.seed = seed;
            FILE* f = std::fopen(out.c_str(), "wb");
            if (!f) throw std::runtime_error("cannot write " + out);
            synth::generate(g, [&](const uint8_t* p, size_t n) { std::fwrite(p, 1, n, f); });
            std::fclose(f);
        },
        py::arg("out"), py::arg("messages") = 1'000'000, py::arg("symbols") = 8, py::arg("seed") = 1,
        "Write a synthetic ITCH 5.0 file.");
}
