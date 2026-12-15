// tr_gen: write a synthetic ITCH 5.0 day.
//   tr_gen --out data/synth.itch --messages 5000000 --symbols 8 --seed 1
#include <cstdio>

#include "tr/synth/generator.hpp"
#include "tr/util/args.hpp"

int main(int argc, char** argv) try {
    tr::Args a(argc, argv);
    tr::synth::GenConfig cfg;
    cfg.seed = uint64_t(a.num("seed", 1));
    cfg.num_symbols = uint32_t(a.num("symbols", 8));
    cfg.num_messages = uint64_t(a.num("messages", 1'000'000));
    cfg.informed_rate = a.num("informed", cfg.informed_rate);
    cfg.noise_take_rate = a.num("noise", cfg.noise_take_rate);
    cfg.fv_move_rate = a.num("fv-move", cfg.fv_move_rate);
    cfg.fv_jump_max = int(a.num("fv-jump", cfg.fv_jump_max));
    const std::string out = a.str("out", "synth.itch");
    FILE* f = std::fopen(out.c_str(), "wb");
    if (!f) throw std::runtime_error("cannot write " + out);
    size_t bytes = 0;
    tr::synth::generate(cfg, [&](const uint8_t* p, size_t n) {
        std::fwrite(p, 1, n, f);
        bytes += n;
    });
    std::fclose(f);
    std::printf("wrote %s: %zu bytes, ~%llu messages, %u symbols\n", out.c_str(), bytes,
                static_cast<unsigned long long>(cfg.num_messages), cfg.num_symbols);
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "error: %s\n", e.what());
    return 1;
}
