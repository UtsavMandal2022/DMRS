#include "test.hpp"
#include "tr/itch/parser.hpp"
#include "tr/itch/writer.hpp"

using namespace tr;

namespace {
struct Capture : itch::HandlerBase {
    std::vector<char> types;
    OrderRef ref = 0; Qty qty = 0; Price px = 0; Side side = Side::Buy; Timestamp ts = 0;
    std::string sym;
    OrderRef new_ref = 0; Price cpx = 0;
    void on_stock_directory(const itch::StockDirectory& m) { types.push_back('R'); sym = std::string(m.stock()); }
    void on_add(const itch::AddOrder& m) {
        types.push_back(m.type()); ref = m.ref(); qty = m.shares(); px = m.price(); side = m.side();
        ts = m.timestamp(); sym = std::string(m.stock());
    }
    void on_executed(const itch::OrderExecuted& m) { types.push_back('E'); qty = m.executed(); }
    void on_executed_with_price(const itch::OrderExecutedWithPrice& m) { types.push_back('C'); cpx = m.exec_price(); }
    void on_cancel(const itch::OrderCancel& m) { types.push_back('X'); qty = m.cancelled(); }
    void on_delete(const itch::OrderDelete& m) { types.push_back('D'); ref = m.ref(); }
    void on_replace(const itch::OrderReplace& m) { types.push_back('U'); new_ref = m.new_ref(); px = m.price(); }
    void on_trade(const itch::Trade& m) { types.push_back('P'); px = m.price(); }
};
}  // namespace

TEST(parser_roundtrip_fields) {
    itch::Writer w;
    w.stock_directory(1, 7, "AAPL");
    w.add(34'200'000'000'123ull, 7, 0x0102030405060708ull, Side::Sell, 250, "AAPL", 1'503'400);
    Capture c;
    auto st = itch::parse(w.buffer().data(), w.buffer().size(), c);
    CHECK_EQ(st.messages, uint64_t(2));
    CHECK_EQ(c.ref, uint64_t(0x0102030405060708ull));
    CHECK_EQ(c.qty, Qty(250));
    CHECK_EQ(c.px, Price(1'503'400));
    CHECK(c.side == Side::Sell);
    CHECK_EQ(c.ts, Timestamp(34'200'000'000'123ull));  // 48-bit timestamp
    CHECK(c.sym == "AAPL");                             // right-padding trimmed
}

TEST(parser_all_book_types) {
    itch::Writer w;
    w.add(1, 1, 10, Side::Buy, 100, "X", 100);
    w.add_mpid(2, 1, 11, Side::Buy, 100, "X", 100, "ABCD");
    w.executed(3, 1, 10, 40, 1);
    w.executed_with_price(4, 1, 10, 10, 2, 9900);
    w.cancel(5, 1, 11, 30);
    w.replace(6, 1, 11, 12, 50, 105);
    w.del(7, 1, 12);
    w.trade(8, 1, 0, Side::Buy, 10, "X", 777, 3);
    Capture c;
    itch::parse(w.buffer().data(), w.buffer().size(), c);
    const std::vector<char> want = {'A', 'F', 'E', 'C', 'X', 'U', 'D', 'P'};
    CHECK(c.types == want);
    CHECK_EQ(c.cpx, Price(9900));
    CHECK_EQ(c.new_ref, OrderRef(12));
    CHECK_EQ(c.px, Price(777));
}

TEST(parser_rejects_malformed) {
    itch::Writer w;
    const uint8_t unknown[5] = {'z', 0, 0, 0, 0};
    w.raw(unknown, 5);                 // unknown type: skipped, counted
    uint8_t short_add[10] = {'A'};
    w.raw(short_add, 10);              // wrong length for 'A'
    w.del(1, 1, 99);                   // still parsed after the bad record
    Capture c;
    auto st = itch::parse(w.buffer().data(), w.buffer().size(), c);
    CHECK_EQ(st.unknown_type, uint64_t(1));
    CHECK_EQ(st.bad_length, uint64_t(1));
    CHECK(c.types == std::vector<char>{'D'});
    // Truncated final record.
    auto buf = w.buffer();
    buf.resize(buf.size() - 3);
    Capture c2;
    auto st2 = itch::parse(buf.data(), buf.size(), c2);
    CHECK(st2.truncated);
}
