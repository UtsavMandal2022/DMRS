#pragma once
// Deterministic PRNG (xoshiro256** seeded by splitmix64).
//
// std::uniform_int_distribution and friends are implementation-defined, so the
// same seed gives different streams on libstdc++ vs libc++. Every random draw
// that can influence the output log goes through this class instead, which
// keeps output hashes identical across compilers and platforms.
#include <cstdint>

namespace tr {

class Rng {
public:
    explicit Rng(uint64_t seed = 1) {
        for (auto& w : s_) w = splitmix(seed);
    }
    uint64_t next() {
        const uint64_t r = rotl(s_[1] * 5, 7) * 9;
        const uint64_t t = s_[1] << 17;
        s_[2] ^= s_[0]; s_[3] ^= s_[1]; s_[1] ^= s_[2]; s_[0] ^= s_[3];
        s_[2] ^= t;
        s_[3] = rotl(s_[3], 45);
        return r;
    }
    // Uniform in [0, n). Lemire's multiply-shift; the tiny bias is irrelevant
    // here and the result is fully specified by this code.
    uint64_t below(uint64_t n) { return n == 0 ? 0 : uint64_t((__uint128_t(next()) * n) >> 64); }
    int64_t range(int64_t lo, int64_t hi) { return lo + int64_t(below(uint64_t(hi - lo + 1))); }
    // Uniform in [0, 1) with 53 bits; exact and portable.
    double uniform() { return double(next() >> 11) * 0x1.0p-53; }
    bool chance(double p) { return uniform() < p; }

private:
    static uint64_t rotl(uint64_t x, int k) { return (x << k) | (x >> (64 - k)); }
    static uint64_t splitmix(uint64_t& x) {
        uint64_t z = (x += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint64_t s_[4];
};

}  // namespace tr
