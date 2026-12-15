"""Example Python strategy: the same passive market maker as the C++ reference,
written against the tickreplay Python API.

    PYTHONPATH=build python strategies/mm.py data/synth.itch SYNA
"""
import sys

import tickreplay as tr


class PyMarketMaker(tr.Strategy):
    def __init__(self, qty=100, max_pos=1000):
        super().__init__()
        self.qty, self.max_pos = qty, max_pos
        self.slots = {}  # (book, side) -> [order_id, price, cancelling]

    def on_book(self, ctx, b):
        book = ctx.book(b)
        if not (book.has_bid and book.has_ask):
            return
        pos = ctx.position(b)
        self._manage(ctx, b, tr.Side.Buy, pos + self.qty <= self.max_pos, book.best_bid)
        self._manage(ctx, b, tr.Side.Sell, pos - self.qty >= -self.max_pos, book.best_ask)

    def _manage(self, ctx, b, side, want, touch):
        s = self.slots.get((b, side))
        if s is not None:
            oid, px, cancelling = s
            if not cancelling and (not want or px != touch):
                ctx.cancel_order(oid)
                s[2] = True
            return
        if want:
            self.slots[(b, side)] = [ctx.send_order(b, side, touch, self.qty), touch, False]

    def _clear(self, oid):
        for k, s in list(self.slots.items()):
            if s[0] == oid:
                del self.slots[k]

    def on_fill(self, ctx, f):
        if f.leaves == 0:
            self._clear(f.order_id)

    def on_cancel(self, ctx, oid, qty):
        self._clear(oid)

    def on_cancel_reject(self, ctx, oid):
        self._clear(oid)


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else "data/synth.itch"
    symbols = sys.argv[2].split(",") if len(sys.argv) > 2 else ["SYNA"]
    for model in (tr.FillModel.Naive, tr.FillModel.QueueAware):
        cfg = tr.SimConfig()
        cfg.symbols = symbols
        cfg.fill_model = model
        r = tr.run(path, cfg, PyMarketMaker())
        print(f"{model.name:10s} fills={r['fills']:7d} pnl=${r['total_pnl']:10.2f} "
              f"markout1s={r['markouts'][-1]['per_share_cents']:+.3f}c "
              f"wall={r['wall_seconds']:.2f}s hash={r['log_hash']}")


if __name__ == "__main__":
    main()
