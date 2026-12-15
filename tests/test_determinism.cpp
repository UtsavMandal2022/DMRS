#include "test.hpp"
#include "tr/sim/simulator.hpp"
#include "tr/strategies/market_maker.hpp"
#include "tr/synth/generator.hpp"

using namespace tr;

namespace {
RunResult run(const std::vector<uint8_t>& data, FillModel m, uint64_t seed, Timestamp jitter) {
    SimConfig cfg;
    cfg.fill_model = m;
    cfg.symbols = {"SYNA", "SYNB"};
    cfg.seed = seed;
    cfg.latency_jitter_ns = jitter;
    MarketMaker mm;
    Simulator sim(cfg, &mm);
    return sim.run(data.data(), data.size());
}
}  // namespace

TEST(generator_is_deterministic) {
    synth::GenConfig g;
    g.num_messages = 50'000;
    g.num_symbols = 3;
    CHECK(synth::generate(g) == synth::generate(g));
    g.seed = 2;
    auto other = synth::generate(g);
    g.seed = 1;
    CHECK(other != synth::generate(g));
}

TEST(replay_is_deterministic) {
    synth::GenConfig g;
    g.num_messages = 200'000;
    g.num_symbols = 4;
    const auto data = synth::generate(g);
    for (FillModel m : {FillModel::Naive, FillModel::QueueAware}) {
        const auto a = run(data, m, 42, 5'000);
        const auto b = run(data, m, 42, 5'000);
        CHECK(a.log_hash == b.log_hash);
        CHECK(a.book_digest == b.book_digest);
        CHECK(a.fills > 0);
        CHECK_EQ(a.book.missing_ref, uint64_t(0));
        const auto c = run(data, m, 43, 5'000);  // different latency draws
        CHECK(a.log_hash != c.log_hash);
        CHECK(a.book_digest == c.book_digest);   // the market itself is unchanged
    }
}
