#pragma once
// Encoder for ITCH 5.0 messages in BinaryFILE framing (2-byte length prefix).
// Used by the synthetic data generator and by tests; the inverse of messages.hpp.
#include <string>
#include <string_view>
#include <vector>

#include "tr/common.hpp"

namespace tr::itch {

class Writer {
public:
    std::vector<uint8_t>& buffer() { return buf_; }
    const std::vector<uint8_t>& buffer() const { return buf_; }
    void clear() { buf_.clear(); }

    void system_event(Timestamp ts, char code) {
        uint8_t* p = begin('S', 0, ts, 12);
        p[11] = uint8_t(code);
    }
    void stock_directory(Timestamp ts, BookId locate, std::string_view sym) {
        uint8_t* p = begin('R', locate, ts, 39);
        symbol(p + 11, sym);
        p[19] = 'Q'; p[20] = 'N';
        put_be32(p + 21, 100);
        p[25] = 'N'; p[26] = 'C'; p[27] = 'Z'; p[28] = ' '; p[29] = 'P'; p[30] = 'N'; p[31] = ' ';
        p[32] = '1'; p[33] = 'N';
        put_be32(p + 34, 0);
        p[38] = 'N';
    }
    void trading_action(Timestamp ts, BookId locate, std::string_view sym, char state) {
        uint8_t* p = begin('H', locate, ts, 25);
        symbol(p + 11, sym);
        p[19] = uint8_t(state);
        p[20] = ' ';
        std::memcpy(p + 21, "    ", 4);
    }
    void add(Timestamp ts, BookId locate, OrderRef ref, Side side, Qty qty, std::string_view sym, Price px) {
        uint8_t* p = begin('A', locate, ts, 36);
        put_be64(p + 11, ref);
        p[19] = side == Side::Buy ? 'B' : 'S';
        put_be32(p + 20, qty);
        symbol(p + 24, sym);
        put_be32(p + 32, px);
    }
    void add_mpid(Timestamp ts, BookId locate, OrderRef ref, Side side, Qty qty, std::string_view sym, Price px,
                  std::string_view mpid) {
        uint8_t* p = begin('F', locate, ts, 40);
        put_be64(p + 11, ref);
        p[19] = side == Side::Buy ? 'B' : 'S';
        put_be32(p + 20, qty);
        symbol(p + 24, sym);
        put_be32(p + 32, px);
        std::memset(p + 36, ' ', 4);
        std::memcpy(p + 36, mpid.data(), std::min<size_t>(4, mpid.size()));
    }
    void executed(Timestamp ts, BookId locate, OrderRef ref, Qty qty, uint64_t match) {
        uint8_t* p = begin('E', locate, ts, 31);
        put_be64(p + 11, ref);
        put_be32(p + 19, qty);
        put_be64(p + 23, match);
    }
    void executed_with_price(Timestamp ts, BookId locate, OrderRef ref, Qty qty, uint64_t match, Price px) {
        uint8_t* p = begin('C', locate, ts, 36);
        put_be64(p + 11, ref);
        put_be32(p + 19, qty);
        put_be64(p + 23, match);
        p[31] = 'Y';
        put_be32(p + 32, px);
    }
    void cancel(Timestamp ts, BookId locate, OrderRef ref, Qty qty) {
        uint8_t* p = begin('X', locate, ts, 23);
        put_be64(p + 11, ref);
        put_be32(p + 19, qty);
    }
    void del(Timestamp ts, BookId locate, OrderRef ref) {
        uint8_t* p = begin('D', locate, ts, 19);
        put_be64(p + 11, ref);
    }
    void replace(Timestamp ts, BookId locate, OrderRef old_ref, OrderRef new_ref, Qty qty, Price px) {
        uint8_t* p = begin('U', locate, ts, 35);
        put_be64(p + 11, old_ref);
        put_be64(p + 19, new_ref);
        put_be32(p + 27, qty);
        put_be32(p + 31, px);
    }
    void trade(Timestamp ts, BookId locate, OrderRef ref, Side side, Qty qty, std::string_view sym, Price px,
               uint64_t match) {
        uint8_t* p = begin('P', locate, ts, 44);
        put_be64(p + 11, ref);
        p[19] = side == Side::Buy ? 'B' : 'S';
        put_be32(p + 20, qty);
        symbol(p + 24, sym);
        put_be32(p + 32, px);
        put_be64(p + 36, match);
    }
    // Raw escape hatch for tests (malformed / unknown messages).
    void raw(const void* data, uint16_t len) {
        const size_t off = buf_.size();
        buf_.resize(off + 2 + len);
        put_be16(buf_.data() + off, len);
        std::memcpy(buf_.data() + off + 2, data, len);
    }

private:
    uint8_t* begin(char type, BookId locate, Timestamp ts, uint16_t len) {
        const size_t off = buf_.size();
        buf_.resize(off + 2 + len, 0);
        uint8_t* f = buf_.data() + off;
        put_be16(f, len);
        uint8_t* p = f + 2;
        p[0] = uint8_t(type);
        put_be16(p + 1, locate);
        put_be16(p + 3, 0);
        put_be48(p + 5, ts);
        return p;
    }
    static void symbol(uint8_t* p, std::string_view s) {
        std::memset(p, ' ', 8);
        std::memcpy(p, s.data(), std::min<size_t>(8, s.size()));
    }
    std::vector<uint8_t> buf_;
};

}  // namespace tr::itch
