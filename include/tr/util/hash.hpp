#pragma once
// FNV-1a 64-bit. Used for the determinism digests: not cryptographic, but any
// divergence in the output stream changes it, which is all CI needs.
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace tr {

class Fnv1a {
public:
    void update(const void* data, size_t n) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < n; ++i) {
            h_ ^= p[i];
            h_ *= 0x100000001B3ull;
        }
    }
    void update(std::string_view s) { update(s.data(), s.size()); }
    template <class T>
    void update_pod(const T& v) { update(&v, sizeof(T)); }  // caller ensures fixed layout/endianness
    void update_u64(uint64_t v) {
        uint8_t b[8];
        for (int i = 0; i < 8; ++i) b[i] = uint8_t(v >> (8 * i));  // explicit little-endian
        update(b, 8);
    }
    uint64_t value() const { return h_; }
    std::string hex() const {
        char buf[17];
        std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(h_));
        return buf;
    }

private:
    uint64_t h_ = 0xCBF29CE484222325ull;
};

}  // namespace tr
