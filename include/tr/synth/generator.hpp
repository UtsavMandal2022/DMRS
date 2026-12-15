#pragma once
// Synthetic ITCH 5.0 day generator.
//
// Not a realistic market, but a *structurally* valid ITCH stream with the
// property the fidelity study needs: adverse selection. Each symbol has a
// latent fair value doing a random walk. Liquidity providers rest orders a few
// ticks around it; noise takers hit the touch at random; informed takers
// sweep any quote that is stale relative to fair value. Executions are emitted
// in strict price-time (FIFO) order, as the real matching engine would.
//
// All randomness comes from tr::Rng, so a (seed, config) pair defines the file
// byte for byte on every platform.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tr::synth {

struct GenConfig {
    uint64_t seed = 1;
    uint32_t num_symbols = 8;
    uint64_t num_messages = 1'000'000;  // approximate
    double informed_rate = 0.5;         // chance an informed taker acts on a stale quote each step
    double noise_take_rate = 0.03;      // per step: uninformed marketable order
    double fv_move_rate = 0.03;         // per step: fair value moves
    int fv_jump_max = 2;                // a move is 1..fv_jump_max ticks
    double burst_prob = 0.7;            // share of messages arriving in bursts
    double burst_gap_ns = 20'000;       // max gap between messages in a burst
};

std::vector<uint8_t> generate(const GenConfig& cfg);

// Streaming variant for large files: `sink` receives encoded chunks.
void generate(const GenConfig& cfg, const std::function<void(const uint8_t*, size_t)>& sink);

// Names used for synthetic symbols: SYNA, SYNB, ...
std::vector<std::string> symbol_names(uint32_t n);

}  // namespace tr::synth
