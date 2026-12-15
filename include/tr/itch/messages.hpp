#pragma once
// NASDAQ TotalView-ITCH 5.0 message views.
//
// Each view wraps a pointer into the input buffer and decodes fields lazily on
// access: nothing is copied, nothing is allocated. Offsets follow the ITCH 5.0
// specification; every message starts with the same 11-byte header:
//   [0] type  [1..2] stock locate  [3..4] tracking number  [5..10] timestamp
#include <array>
#include <string_view>

#include "tr/common.hpp"

namespace tr::itch {

struct Header {
    const uint8_t* p;
    char type() const { return char(p[0]); }
    BookId locate() const { return be16(p + 1); }
    uint16_t tracking() const { return be16(p + 3); }
    Timestamp timestamp() const { return be48(p + 5); }
};

// Stock symbols are 8 ASCII bytes, right-padded with spaces.
inline std::string_view trim_symbol(const uint8_t* p) {
    size_t n = 8;
    while (n > 0 && p[n - 1] == ' ') --n;
    return {reinterpret_cast<const char*>(p), n};
}

inline Side decode_side(uint8_t c) { return c == 'B' ? Side::Buy : Side::Sell; }

struct SystemEvent : Header {  // 'S'
    static constexpr size_t kSize = 12;
    char event_code() const { return char(p[11]); }
};

struct StockDirectory : Header {  // 'R'
    static constexpr size_t kSize = 39;
    std::string_view stock() const { return trim_symbol(p + 11); }
    char market_category() const { return char(p[19]); }
    uint32_t round_lot_size() const { return be32(p + 21); }
};

struct TradingAction : Header {  // 'H'
    static constexpr size_t kSize = 25;
    std::string_view stock() const { return trim_symbol(p + 11); }
    char trading_state() const { return char(p[19]); }  // H halted, P paused, Q quotation, T trading
};

struct AddOrder : Header {  // 'A'
    static constexpr size_t kSize = 36;
    OrderRef ref() const { return be64(p + 11); }
    Side side() const { return decode_side(p[19]); }
    Qty shares() const { return be32(p + 20); }
    std::string_view stock() const { return trim_symbol(p + 24); }
    Price price() const { return be32(p + 32); }
};

struct AddOrderMpid : AddOrder {  // 'F' -- identical layout plus attribution
    static constexpr size_t kSize = 40;
    std::string_view attribution() const { return {reinterpret_cast<const char*>(p + 36), 4}; }
};

struct OrderExecuted : Header {  // 'E'
    static constexpr size_t kSize = 31;
    OrderRef ref() const { return be64(p + 11); }
    Qty executed() const { return be32(p + 19); }
    uint64_t match() const { return be64(p + 23); }
};

struct OrderExecutedWithPrice : Header {  // 'C'
    static constexpr size_t kSize = 36;
    OrderRef ref() const { return be64(p + 11); }
    Qty executed() const { return be32(p + 19); }
    uint64_t match() const { return be64(p + 23); }
    bool printable() const { return p[31] == 'Y'; }
    Price exec_price() const { return be32(p + 32); }
};

struct OrderCancel : Header {  // 'X'
    static constexpr size_t kSize = 23;
    OrderRef ref() const { return be64(p + 11); }
    Qty cancelled() const { return be32(p + 19); }
};

struct OrderDelete : Header {  // 'D'
    static constexpr size_t kSize = 19;
    OrderRef ref() const { return be64(p + 11); }
};

struct OrderReplace : Header {  // 'U'
    static constexpr size_t kSize = 35;
    OrderRef orig_ref() const { return be64(p + 11); }
    OrderRef new_ref() const { return be64(p + 19); }
    Qty shares() const { return be32(p + 27); }
    Price price() const { return be32(p + 31); }
};

struct Trade : Header {  // 'P' -- execution against a non-displayed order
    static constexpr size_t kSize = 44;
    OrderRef ref() const { return be64(p + 11); }
    Side side() const { return decode_side(p[19]); }
    Qty shares() const { return be32(p + 20); }
    std::string_view stock() const { return trim_symbol(p + 24); }
    Price price() const { return be32(p + 32); }
    uint64_t match() const { return be64(p + 36); }
};

struct CrossTrade : Header {  // 'Q'
    static constexpr size_t kSize = 40;
    uint64_t shares() const { return be64(p + 11); }
    std::string_view stock() const { return trim_symbol(p + 19); }
    Price price() const { return be32(p + 27); }
    uint64_t match() const { return be64(p + 31); }
    char cross_type() const { return char(p[39]); }
};

struct BrokenTrade : Header {  // 'B'
    static constexpr size_t kSize = 19;
    uint64_t match() const { return be64(p + 11); }
};

// Expected payload length for every ITCH 5.0 message type; 0 = unknown type.
constexpr std::array<uint8_t, 256> make_size_table() {
    std::array<uint8_t, 256> t{};
    t['S'] = 12; t['R'] = 39; t['H'] = 25; t['Y'] = 20; t['L'] = 26; t['V'] = 35;
    t['W'] = 12; t['K'] = 28; t['J'] = 35; t['h'] = 21; t['A'] = 36; t['F'] = 40;
    t['E'] = 31; t['C'] = 36; t['X'] = 23; t['D'] = 19; t['U'] = 35; t['P'] = 44;
    t['Q'] = 40; t['B'] = 19; t['I'] = 50; t['N'] = 20; t['O'] = 48;
    return t;
}
inline constexpr std::array<uint8_t, 256> kMessageSize = make_size_table();

}  // namespace tr::itch
