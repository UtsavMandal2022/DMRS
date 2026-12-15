#pragma once
// Zero-copy, allocation-free ITCH 5.0 parser.
//
// Input is the standard NASDAQ "BinaryFILE" framing used by the public sample
// files: each message is preceded by a 2-byte big-endian length. The parser
// walks the buffer once and dispatches each message, as a lightweight view, to
// a handler with static (template) dispatch -- no virtual calls, no copies, no
// heap. Handlers inherit HandlerBase and override only what they need.
#include <cstddef>

#include "tr/itch/messages.hpp"

namespace tr::itch {

struct HandlerBase {
    void on_system_event(const SystemEvent&) {}
    void on_stock_directory(const StockDirectory&) {}
    void on_trading_action(const TradingAction&) {}
    void on_add(const AddOrder&) {}            // both 'A' and 'F'
    void on_executed(const OrderExecuted&) {}
    void on_executed_with_price(const OrderExecutedWithPrice&) {}
    void on_cancel(const OrderCancel&) {}
    void on_delete(const OrderDelete&) {}
    void on_replace(const OrderReplace&) {}
    void on_trade(const Trade&) {}
    void on_cross_trade(const CrossTrade&) {}
    void on_broken_trade(const BrokenTrade&) {}
    void on_other(const Header&) {}            // types the book does not need
    // Return false to stop parsing early.
    bool keep_going() const { return true; }
};

struct ParseStats {
    uint64_t messages = 0;
    uint64_t bytes = 0;
    uint64_t unknown_type = 0;   // well-framed but not an ITCH 5.0 type
    uint64_t bad_length = 0;     // framing length disagrees with the spec
    bool truncated = false;      // buffer ended mid-message
};

// Dispatch exactly one message. `p` points at the type byte, `len` is the
// framed length. Returns false if the message was malformed.
template <class H>
inline bool dispatch(const uint8_t* p, size_t len, H& h, ParseStats& st) {
    const uint8_t type = p[0];
    const uint8_t want = kMessageSize[type];
    if (want == 0) { ++st.unknown_type; return true; }
    if (len != want) { ++st.bad_length; return false; }
    switch (type) {
        case 'A': h.on_add(AddOrder{{p}}); break;
        case 'F': h.on_add(AddOrder{{p}}); break;  // layout is a prefix-compatible superset
        case 'E': h.on_executed(OrderExecuted{{p}}); break;
        case 'C': h.on_executed_with_price(OrderExecutedWithPrice{{p}}); break;
        case 'X': h.on_cancel(OrderCancel{{p}}); break;
        case 'D': h.on_delete(OrderDelete{{p}}); break;
        case 'U': h.on_replace(OrderReplace{{p}}); break;
        case 'P': h.on_trade(Trade{{p}}); break;
        case 'Q': h.on_cross_trade(CrossTrade{{p}}); break;
        case 'B': h.on_broken_trade(BrokenTrade{{p}}); break;
        case 'S': h.on_system_event(SystemEvent{{p}}); break;
        case 'R': h.on_stock_directory(StockDirectory{{p}}); break;
        case 'H': h.on_trading_action(TradingAction{{p}}); break;
        default: h.on_other(Header{p}); break;
    }
    return true;
}

// Parse a whole buffer. Malformed messages are counted and skipped using the
// framing length, so one corrupt record cannot desynchronise the stream.
template <class H>
ParseStats parse(const uint8_t* data, size_t size, H& h) {
    ParseStats st;
    size_t off = 0;
    while (off + 2 <= size) {
        const size_t len = be16(data + off);
        if (len == 0 || off + 2 + len > size) { st.truncated = (len != 0); break; }
        dispatch(data + off + 2, len, h, st);
        ++st.messages;
        off += 2 + len;
        if (!h.keep_going()) break;
    }
    st.bytes = off;
    return st;
}

}  // namespace tr::itch
