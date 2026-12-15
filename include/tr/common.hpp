#pragma once
// Core scalar types shared by every module.
//
// Everything that feeds the deterministic output log is an integer. Prices are
// ITCH fixed-point (4 implied decimals, i.e. units of $0.0001), quantities are
// share counts, times are nanoseconds since midnight. Floating point only
// appears in model inference, and never in the log.
#include <cstdint>
#include <cstring>

namespace tr {

using Price = uint32_t;      // $0.0001 units, as on the ITCH wire
using Qty = uint32_t;        // shares
using OrderRef = uint64_t;   // exchange order reference number
using Timestamp = uint64_t;  // ns since midnight
using BookId = uint16_t;     // ITCH stock locate code

inline constexpr uint32_t kNone = 0xFFFFFFFFu;
inline constexpr Price kPriceScale = 10000;

enum class Side : uint8_t { Buy = 0, Sell = 1 };

constexpr Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }
constexpr char side_char(Side s) { return s == Side::Buy ? 'B' : 'S'; }

// True if price a is strictly better than b for a resting order on side s.
constexpr bool better(Side s, Price a, Price b) { return s == Side::Buy ? a > b : a < b; }

// Big-endian loads. memcpy keeps them free of alignment and aliasing UB; every
// mainstream compiler lowers memcpy+bswap to a single load + rev instruction.
inline uint16_t be16(const uint8_t* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return __builtin_bswap16(v);
}
inline uint32_t be32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return __builtin_bswap32(v);
}
inline uint64_t be64(const uint8_t* p) {
    uint64_t v;
    std::memcpy(&v, p, 8);
    return __builtin_bswap64(v);
}
inline uint64_t be48(const uint8_t* p) {
    return (uint64_t(be16(p)) << 32) | uint64_t(be32(p + 2));
}

inline void put_be16(uint8_t* p, uint16_t v) { v = __builtin_bswap16(v); std::memcpy(p, &v, 2); }
inline void put_be32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(p, &v, 4); }
inline void put_be64(uint8_t* p, uint64_t v) { v = __builtin_bswap64(v); std::memcpy(p, &v, 8); }
inline void put_be48(uint8_t* p, uint64_t v) {
    put_be16(p, uint16_t(v >> 32));
    put_be32(p + 2, uint32_t(v));
}

}  // namespace tr
