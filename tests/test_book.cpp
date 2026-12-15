#include <unordered_map>

#include "test.hpp"
#include "tr/book/book_manager.hpp"
#include "tr/util/rng.hpp"

using namespace tr;

TEST(book_fifo_and_levels) {
    BookManager m(1024);
    m.add_symbol(1, "X");
    m.add(1, 1, Side::Buy, 100, 1000);
    m.add(1, 2, Side::Buy, 200, 1000);
    m.add(1, 3, Side::Buy, 300, 990);
    m.add(1, 4, Side::Sell, 50, 1010);
    m.add(1, 5, Side::Sell, 70, 1020);
    const OrderBook& b = *m.book(1);
    CHECK_EQ(b.best_bid(), Price(1000));
    CHECK_EQ(b.best_bid_qty(), uint64_t(300));
    CHECK_EQ(b.best_ask(), Price(1010));
    CHECK_EQ(b.level_count(Side::Buy), size_t(2));
    CHECK_EQ(b.level(Side::Buy, 1).price, Price(990));
    CHECK_EQ(b.level(Side::Sell, 1).price, Price(1020));
    std::vector<OrderRef> order;
    b.for_each_order(Side::Buy, 1000, m.order_pool(), [&](const Order& o) { order.push_back(o.ref); });
    CHECK((order == std::vector<OrderRef>{1, 2}));
    CHECK_EQ(b.qty_better_than(Side::Buy, 990), uint64_t(300));
}

TEST(book_exec_cancel_delete) {
    BookManager m(1024);
    m.add_symbol(1, "X");
    m.add(1, 1, Side::Buy, 100, 1000);
    m.add(1, 2, Side::Buy, 200, 1000);
    auto e = m.execute(1, 1, 40, 0, false);
    CHECK(e.kind == BookEvent::Exec && !e.order_gone && e.qty == 40);
    CHECK_EQ(m.book(1)->best_bid_qty(), uint64_t(260));
    e = m.execute(1, 1, 60, 0, false);
    CHECK(e.order_gone);
    e = m.cancel(1, 2, 50);
    CHECK(e.kind == BookEvent::Reduce);
    CHECK_EQ(m.book(1)->best_bid_qty(), uint64_t(150));
    e = m.remove(1, 2);
    CHECK(e.kind == BookEvent::Remove && e.qty == 150);
    CHECK(!m.book(1)->has_bid());
    CHECK_EQ(m.live_orders(), size_t(0));
    m.remove(1, 2);
    CHECK_EQ(m.stats().missing_ref, uint64_t(1));
}

TEST(book_replace_loses_priority) {
    BookManager m(1024);
    m.add_symbol(1, "X");
    m.add(1, 1, Side::Sell, 100, 1000);
    m.add(1, 2, Side::Sell, 100, 1000);
    BookEvent rem, add;
    m.replace(1, 1, 3, 100, 1000, rem, add);
    CHECK(rem.kind == BookEvent::Remove && add.kind == BookEvent::Add);
    CHECK(add.seq > rem.seq);
    std::vector<OrderRef> order;
    m.book(1)->for_each_order(Side::Sell, 1000, m.order_pool(), [&](const Order& o) { order.push_back(o.ref); });
    CHECK((order == std::vector<OrderRef>{2, 3}));
}

// Randomised differential test of the book against a trivially-correct model.
TEST(book_matches_reference_model) {
    BookManager m(64);  // small: forces OrderMap growth and pool reuse
    m.add_symbol(1, "X");
    struct Ref { Side side; Price px; Qty qty; };
    std::unordered_map<OrderRef, Ref> ref;
    Rng rng(7);
    OrderRef next = 1;
    for (int step = 0; step < 200'000; ++step) {
        const uint64_t u = rng.below(100);
        if (u < 45 || ref.empty()) {
            const Side s = rng.chance(0.5) ? Side::Buy : Side::Sell;
            const Price px = Price(s == Side::Buy ? 900 + rng.below(100) : 1001 + rng.below(100));
            const Qty q = Qty(1 + rng.below(500));
            m.add(1, next, s, q, px);
            ref[next++] = {s, px, q};
        } else {
            auto it = ref.begin();
            std::advance(it, ptrdiff_t(rng.below(std::min<size_t>(ref.size(), 16))));
            const OrderRef r = it->first;
            if (u < 75) { m.remove(1, r); ref.erase(it); }
            else {
                const Qty q = Qty(1 + rng.below(it->second.qty));
                if (u < 88) m.execute(1, r, q, 0, false); else m.cancel(1, r, q);
                if ((it->second.qty -= q) == 0) ref.erase(it);
            }
        }
        if (step % 997 == 0) {
            uint64_t bq = 0; Price bb = 0;
            for (auto& [k, v] : ref) if (v.side == Side::Buy && v.px > bb) bb = v.px;
            for (auto& [k, v] : ref) if (v.side == Side::Buy && v.px == bb) bq += v.qty;
            CHECK_EQ(m.book(1)->best_bid(), bb);
            CHECK_EQ(m.book(1)->best_bid_qty(), bq);
            CHECK_EQ(m.live_orders(), ref.size());
        }
    }
    CHECK_EQ(m.stats().missing_ref, uint64_t(0));
}
