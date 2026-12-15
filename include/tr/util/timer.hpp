#pragma once
// Low-overhead timestamp counter for per-message latency measurement.
//
// x86-64: rdtsc, calibrated against steady_clock.
// arm64:  cntvct_el0 (the architectural virtual counter). On recent Apple
//         silicon cntfrq_el0 reports 1 GHz, but the counter only advances in
//         steps of ~41.7 ns (the 24 MHz reference clock, scaled). That is
//         coarser than one book update, so single-message percentiles are
//         quantised; see resolution_ns() and the notes the benchmark prints.
// other:  steady_clock.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>
#include <vector>

namespace tr {

inline uint64_t ticks() {
#if defined(__x86_64__)
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi)::"memory");
    return (uint64_t(hi) << 32) | lo;
#elif defined(__aarch64__)
    uint64_t v;
    __asm__ __volatile__("isb\n\tmrs %0, cntvct_el0" : "=r"(v)::"memory");
    return v;
#else
    return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

// Nanoseconds per tick, measured once.
inline double ns_per_tick() {
    static const double v = [] {
#if defined(__aarch64__)
        uint64_t f;
        __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(f));
        if (f) return 1e9 / double(f);
#endif
        using clk = std::chrono::steady_clock;
        const auto t0 = clk::now();
        const uint64_t c0 = ticks();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const uint64_t c1 = ticks();
        const auto t1 = clk::now();
        const double ns = double(std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        return ns / double(c1 - c0);
    }();
    return v;
}

// Typical (median) non-zero step of the counter, in ns: its real resolution,
// which can be much coarser than ns_per_tick().
inline double resolution_ns() {
    static const double v = [] {
        std::vector<uint64_t> steps(20001);
        for (auto& st : steps) {
            const uint64_t a = ticks();
            uint64_t b = ticks();
            while (b == a) b = ticks();
            st = b - a;
        }
        std::nth_element(steps.begin(), steps.begin() + 10000, steps.end());
        return double(steps[10000]) * ns_per_tick();
    }();
    return v;
}

}  // namespace tr
