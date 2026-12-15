# tickreplay

[![ci](https://github.com/UtsavMandal2022/DMRS/actions/workflows/ci.yml/badge.svg)](https://github.com/UtsavMandal2022/DMRS/actions/workflows/ci.yml)
[![license: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A deterministic market replay simulator(DMRS) in C++20. It replays NASDAQ TotalView-ITCH 5.0
message by message, rebuilds the full-depth (L3, order-by-order) book for every
symbol, lets a strategy place simulated orders against that book through a C++ or
Python API, and models fills with an explicit queue-position and latency model.
A GBDT model runs on every book update inside the event loop.

Same input + same config ⇒ byte-identical event log. CI checks this with golden hashes.

```
 ITCH 5.0 file (mmap)
        │  zero-copy framing, lazy big-endian views, no heap
        ▼
 ┌─────────────┐   BookEvent    ┌────────────────┐  features  ┌──────────┐
 │ ITCH parser ├──────────────▶ │ L3 order books ├──────────▶ │   GBDT   │
 └─────────────┘                └───────┬────────┘            └────┬─────┘
                                        │ book events              │ signal
                                        ▼                          ▼
                     ┌─────────────────────────────┐  on_book  ┌───────────┐
                     │ simulated exchange          │ ◀──────── │ strategy  │
                     │ queue / naive fill model    │  orders   │ C++/Python│
                     │ latency + jitter event queue│ ────────▶ │           │
                     └──────────────┬──────────────┘  fills    └───────────┘
                                    ▼
                    event log ─▶ FNV-1a hash, book digest, PnL, markouts
```

## Components

| | where | what |
|---|---|---|
| ITCH 5.0 parser | `include/tr/itch/` | Frames the file with the 2-byte length prefix, exposes each message as a view over the mmapped bytes with big-endian accessors, and dispatches statically to a handler. No allocation, no copies. |
| L3 book | `include/tr/book/`, `src/book_manager.cpp` | Per-order book per stock: orders and levels in index pools, an intrusive FIFO per price level, an open-addressing order-reference map. Handles A/F/E/C/X/D/U, emits a `BookEvent` per change. |
| Simulated exchange | `src/exchange.cpp`, [`docs/fill_model.md`](docs/fill_model.md) | Queue-aware and naive fill models, latency + seeded jitter, cancel races, maker/taker fees, markouts. |
| Simulator | `src/simulator.cpp` | Merges market messages and simulator events in one deterministic timeline (ties: market first). |
| Model | `include/tr/model/`, `src/gbdt.cpp` | 6 book features; GBDT inference that walks 16 trees at a time branch-free, bit-identical to a plain reference walk. Trained with scikit-learn (`tools/train_model.py`). |
| Python API | `python/bindings.cpp` | pybind11 module `tickreplay`: write strategies in Python, read books, run, get results. |
| Synthetic data | `src/generator.cpp`, `tr_gen` | Agent-based ITCH generator (noise traders, liquidity providers, informed sweeps, bursty arrivals) for tests and benchmarks. |

## Build

Requires CMake ≥ 3.24, a C++20 compiler (tested with Apple clang 21; CI builds GCC
and clang on Linux), and Python 3.10+ for the bindings and tools.

```sh
python -m venv .venv && .venv/bin/pip install -r requirements.txt
.venv/bin/cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DPython_EXECUTABLE=$PWD/.venv/bin/python
.venv/bin/cmake --build build

./build/tr_tests                                  # unit + determinism tests
.venv/bin/python tools/determinism.py             # golden-hash check
PYTHONPATH=build .venv/bin/python tests/test_python.py
```

Options: `-DTR_PYTHON=OFF` skips the bindings; `-DTR_SANITIZE=ON` builds with ASan + UBSan.

## Running

```sh
# synthetic day: 20M messages, 8 symbols (SYNA, SYNB, ...)
./build/tr_gen --out data/synth.itch --messages 20000000 --symbols 8 --seed 1

# reference market maker, queue-aware fills, 20 us order latency
./build/tr_replay --file data/synth.itch --symbols SYNA,SYNB --fill queue --latency-us 20 --log out.log

# same, but pull the quote the model says is about to be picked off
./build/tr_replay --file data/synth.itch --symbols SYNA --fill queue \
    --model models/mid.gbdt --use-signal --threshold 0.1

./build/tr_bench --file data/synth.itch --symbols SYNA      # throughput + latency tables

# real day: validate every book, then trade 09:30-15:55 with the real-data model
./build/tr_check  --file data/07302019.NASDAQ_ITCH50 --top 25
./build/tr_replay --file data/07302019.NASDAQ_ITCH50 --symbols AAPL,MSFT --rth \
    --fill queue --latency-us 20 --model models/mid_real.gbdt --use-signal --threshold 0.25
```

### Python strategies

```python
import tickreplay as tr

class Joiner(tr.Strategy):
    def on_book(self, ctx, b):
        book = ctx.book(b)
        if book.has_bid and ctx.position(b) < 500:
            ctx.send_order(b, tr.Side.Buy, book.best_bid, 100)

    def on_fill(self, ctx, fill):
        print(fill.exchange_time, fill.price, fill.qty, fill.liquidity)

cfg = tr.SimConfig()
cfg.symbols = ["SYNA"]
cfg.fill_model = tr.FillModel.QueueAware
cfg.order_latency_ns = 20_000
r = tr.run("data/synth.itch", cfg, Joiner())
print(r["total_pnl"], r["fills"], r["log_hash"])
```

`strategies/mm.py` is the full market maker in Python. On the same input it
produces the same log hash as the C++ `tr.MarketMaker` (checked in
`tests/test_python.py`).

### Real NASDAQ data

`tools/download_itch.sh 07302019` fetches a NASDAQ sample day from
emi.nasdaq.com into `data/` (8–13 GB uncompressed per day). `tr_check` replays a
day through every book and reports integrity counters. The results below use three
real days, each with a fixed role:

| day | role | messages | missing refs | duplicate refs | overfills | live orders at end |
|---|---|---:|---:|---:|---:|---:|
| 2019-01-30 | train the model | 368.4M | 0 | 0 | 0 | 0 |
| 2019-03-27 | choose the signal threshold | 422.3M | 0 | 0 | 0 | 0 |
| 2019-07-30 | benchmark and fidelity test | 282.2M | 0 | 0 | 0 | 0 |

Every message type parses (no unknown types, no bad lengths). Every order the
feed references exists, no execution exceeds an order's size, and every book is
empty at the end of the day. Some books do cross during regular hours (707 updates
on 2019-07-30), but 688 of those happen while the stock is halted, paused or
in a quoting period, when the exchange does not match. The other 19 are in one
illiquid name. Full reports: [`results/check_*.txt`](results/).

## Results

Apple M4 Pro, single core, Apple clang 21, Release build.

### Throughput on a real day (2019-07-30, 282M messages, 8,850 books)

| stage | M msgs/s | ns/msg | full day |
|---|---:|---:|---:|
| parse + decode | 130.9 | 7.6 | 2.2 s |
| parse + full-depth book, all symbols | 12.7 | 78.7 | 22 s |
| full simulator: all books + market maker on AAPL + GBDT on every AAPL update | 9.0 | 111.1 | 31 s |

Best of 2 runs, file already in the page cache. Peak live orders on that day: 1.96M.
Raw output: [`results/bench_m4pro_real.md`](results/bench_m4pro_real.md).

### Per-component latency on the real day (ns)

| component | mean | p50 | p99 | p99.9 |
|---|---:|---:|---:|---:|
| parse + decode, single message | 12.1 | 0 | 42 | 208 |
| parse + decode, 64-message window | 5.7 | 5.9 | 7.8 | 20.2 |
| book update, single message | 152.5 | 125 | 500 | 1,000 |
| book update, 64-message window | 82.9 | 76.5 | 179 | 700 |
| feature extraction, single | 27.7 | 41 | 209 | 334 |
| GBDT (100 trees, depth 4), single eval | 204 | 208 | 250 | 2,333 |
| GBDT, 64-eval window | 180.8 | 179 | 225 | 338 |

How to read this:

* The timer is the arm64 virtual counter (`cntvct_el0`, `rdtsc` on x86). On the M4
  it reports 1 GHz, but the value advances in **~42 ns steps**, which
  `resolution_ns()` measures at startup. Anything faster than one step shows as
  0 or 42, so the single-message rows are quantised. The window rows time 64
  operations and divide by 64. They give a usable distribution for sub-step
  operations, at the cost of smoothing the tail.
* Each single-message measurement includes an `isb` serialization, which costs
  more than a parse. That is why single rows have higher means than window rows.
* Book updates are about 2× slower than on the 8-symbol synthetic file
  (37.8 ns per update in a window there). The difference is cache misses: with 8,850
  books and up to 2M live orders, the order map and price levels no longer fit
  in cache. The synthetic numbers are kept below as a best case.
* The GBDT speedup came from evaluating 16 trees at once with a branch-free
  traversal. Leaves loop to themselves, so every tree in a group takes the
  group's max depth with no branch per tree. It went from ~400 ns to ~185 ns.
  Sums are accumulated in tree order, so the output is bit-identical to the
  plain recursive walk (tested). The p99.9 of single evals (2.3 µs) is
  interrupts and page faults landing inside a sample; the window row is the
  steady-state cost.

### Fidelity study on real data

The same passive market maker runs on 2019-07-30 under three fill models and four order
latencies. It joins the touch with 100 shares on both sides, holds at most ±1,000
shares, and re-quotes when the touch moves. It trades AAPL, MSFT, AMD, INTC, MU, FB, CSCO and PFE, from
09:30 to 15:55. The model was trained on 2019-01-30 (out-of-sample R² 0.134 on the
last 20% of that day, [`results/train_real.txt`](results/train_real.txt)). Its
threshold (0.25¢) was the best net PnL on 2019-03-27
([`results/threshold_validation_real.txt`](results/threshold_validation_real.txt)).
The test day was not used for either.

Net PnL by order latency:

| configuration | 1 µs | 20 µs | 100 µs | 500 µs |
|---|---:|---:|---:|---:|
| naive (fill on touch) | −$7,664 | −$6,916 | −$5,180 | −$5,224 |
| queue-aware | +$1,219 | +$596 | −$5,243 | −$7,940 |
| queue-aware + GBDT signal | +$1,722 | +$1,947 | −$2,226 | −$6,181 |

1 ms markout, cents per share (negative means the price moved against our fill):

| configuration | 1 µs | 20 µs | 100 µs | 500 µs |
|---|---:|---:|---:|---:|
| naive | −0.066 | −0.063 | −0.078 | −0.098 |
| queue-aware | −0.161 | −0.208 | −0.301 | −0.351 |
| queue-aware + GBDT signal | −0.124 | −0.165 | −0.278 | −0.350 |

Shares filled at 1 µs: naive 9.24M, queue-aware 3.16M, queue-aware + signal 2.01M.
Full table: [`results/fidelity_real.md`](results/fidelity_real.md)
(JSON with log hashes: [`results/fidelity_real.json`](results/fidelity_real.json)).
Reproduce with `tools/fidelity.py --extra=--rth`.

What it shows:

* **The naive model gets volume, adverse selection and latency all wrong.**
  It fills 2.9× the shares and reports a third of the adverse selection per share
  (−0.066¢ against −0.161¢ at 1 ms). It fills on every touch, including the ones
  where the price bounces and the real queue was never reached. Those are
  the benign fills.
* **Only the queue-aware model shows that latency matters.** Under the naive model, going
  from 1 µs to 500 µs barely changes the markout and net PnL even improves.
  Under queue-aware fills the markout more than doubles in size, and a small
  profit at 1–20 µs becomes a loss of $5–8k at 100–500 µs. Arriving late means
  arriving behind more of the queue, and getting filled only when the level is
  swept. The naive model cannot represent that.
* **The PnL sign is not the robust part.** On real data the naive model is the
  one that *loses*. Rebates (0.2¢/share) cover its mild per-share adverse
  selection, but not its ~0.24¢ 1-second markout over 9M shares. On synthetic data (below)
  naive looked hugely profitable. What carries over is that the two
  models disagree by thousands of dollars and by 2–4× on per-share selection.
  A naive backtest is wrong by a large margin in either direction.
* **The signal helps at every latency**, by $0.5–3k, mostly by skipping the
  fills that would have been run over. One day and eight names is far too little
  to call +$1.9k a real edge: the per-share markouts are the more stable
  statistic.

### Synthetic data (best case and controlled study)

`build/tr_gen` makes a synthetic day with planted adverse selection. On it the
benchmark fits in cache and the fidelity effect is large by construction.

Throughput (20M messages, 8 symbols, best of 5): parse 166.1 M msgs/s, parse +
book 26.8 M msgs/s (37.3 ns), full simulator 11.9 M msgs/s (84.3 ns).
Raw output: [`results/bench_m4pro.md`](results/bench_m4pro.md).

Fidelity on the 5M-message synthetic test file (seed 1, 4 symbols), net PnL:

| configuration | 1 µs | 20 µs | 100 µs | 500 µs |
|---|---:|---:|---:|---:|
| naive (fill on touch) | +$75,162 | +$77,876 | +$80,369 | +$80,699 |
| queue-aware | −$12,211 | −$13,596 | −$13,312 | −$13,456 |
| queue-aware + GBDT signal | +$11,910 | +$9,445 | +$11,965 | +$11,024 |

Here naive fills are free options: 2.6× the volume, and 90% of the "profit" is
rebates. Queue-aware fills turn the 1-second markout from +0.03¢ to −0.30¢ per
share, and the strategy loses money. The synthetic generator has no competition
for queue position, so latency barely matters there. That is the main thing
the real day changes. Full table: [`results/fidelity.md`](results/fidelity.md).

## Determinism

The goal is that the log, a line per order, ack, fill, cancel and reject with
the market timestamp, is byte-identical across runs, build types and compilers.

* All decisions use integers. Prices, cash and fees are fixed-point `int64`.
  Floats appear only in model features and the GBDT output. These are computed
  with `-ffp-contract=off -fno-fast-math`, no libm calls, and a fixed summation
  order. So they are IEEE-deterministic, and any threshold decision on them is
  deterministic.
* One event timeline: a priority queue keyed by `(time, insertion sequence)`,
  with documented tie-breaks. No wall-clock time, no threads, no unordered
  iteration in any decision path.
* Randomness (latency jitter) comes from a seeded xoshiro256** generator.
* Every run reports an FNV-1a hash of the log and a digest of every top-of-book
  change.
* `tools/determinism.py` generates a 2M-message file, runs 4 configs (naive,
  queue, queue + jitter, queue + model) twice each, and checks the input
  sha256, log sha256, log hash, book digest and fill count against
  `tests/golden/determinism.json`. CI runs it on Ubuntu GCC, Ubuntu clang, macOS
  clang, and an ASan/UBSan Debug build. Locally, the `-O0` sanitizer build and
  the Release build give the same hashes.

## Where this simulator is wrong

A backtest is only as good as its known errors. These are the ones I know about:

1. **Simulated orders do not affect the market.** A simulated taker takes 300
   shares, and those 300 shares stay in the book, where historical orders still
   trade with them. A simulated resting order that should be ahead in the queue does not
   push historical orders back, and nobody reacts to our quotes. This is right for
   small size and wrong for anything that would move the market.
2. **Queue position is approximated.** We join at the back of the *visible*
   queue. Hidden and reserve size at our price is unknown, so the real queue
   ahead may be longer. A `U` replace is a remove plus an add with a new
   sequence number, so the replaced order loses priority, as on NASDAQ. The
   book side is checked on real days (21–35M `U` messages a day, zero missing
   refs), but our own queue position is only checked against hand-written cases.
3. **Hidden executions are ignored by default.** `P` messages could mean the
   displayed queue was exhausted, but midpoint and pegged trades make them
   unreliable. Turning `hidden_trades_fill` on is a guess either way.
4. **One latency for everything.** Market-data delay, compute and wire are one
   number on the order path. The strategy sees each message the instant it
   is published. Real systems see data late *and* send late, and the jitter
   on each differs.
5. **No auctions.** Opening and closing cross messages are parsed, but
   simulated orders do not take part in the cross.
6. **Several own orders at one price** are each treated as joining the back of
   the queue at their own arrival. That is right in principle but only lightly
   tested. The candidate list per event is capped at 64 orders.
7. **Fees are flat.** Real NASDAQ fees are tiered by monthly volume and differ
   by tape and order type.
8. **The real-data study is small.** One test day, eight liquid names, one
   strategy. Net PnL of a few thousand dollars is within day-to-day noise. The
   size of the naive-vs-queue gap in markouts and volume is the result. The
   synthetic study is a controlled check with adverse selection built into the generator,
   so its effect sizes are a property of that generator.
9. **Determinism is checked on three toolchains, not proven in general.** The
   golden file was produced on macOS arm64 (Apple clang) and CI reproduces it
   bit for bit on Ubuntu x86-64 with GCC and with clang. Other compilers, or
   flags that allow FP contraction, could still diverge in the model path.
10. **Benchmarks run from the page cache.** The real-day numbers assume the
    file is already in memory. The first pass over a fresh 8.7 GB mmap is
    bound by page faults: `tr_check` (all books plus per-symbol stats) runs at
    about 7.7M msgs/s on it.

## Layout

```
include/tr/   headers: itch/ book/ sim/ model/ synth/ strategies/ util/
src/          book manager, exchange, simulator, gbdt, generator
apps/         tr_replay, tr_bench, tr_gen, tr_features
python/       pybind11 bindings
strategies/   mm.py (Python market maker)
tools/        train_model.py, fidelity.py, determinism.py, download_itch.sh
tests/        C++ tests, Python test, golden hashes
results/      benchmark and study outputs
docs/         fill_model.md
```

## License

MIT, see [LICENSE](LICENSE).
