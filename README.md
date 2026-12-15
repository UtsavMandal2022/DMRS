# tickreplay

[![ci](https://github.com/UtsavMandal2022/Deterministic-Market-Replay-Simulator/actions/workflows/ci.yml/badge.svg)](https://github.com/UtsavMandal2022/Deterministic-Market-Replay-Simulator/actions/workflows/ci.yml)
[![license: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

A deterministic market replay simulator in C++20. It replays NASDAQ TotalView-ITCH 5.0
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

`tools/download_itch.sh 01302019` fetches a NASDAQ sample day from
emi.nasdaq.com into `data/` (several GB uncompressed). The parser and book handle
the full message set. Every result below is from **synthetic** data; I have not
yet run the published numbers on a real day.

## Results

All numbers: Apple M4 Pro, single core, Apple clang 21, Release build, synthetic data.

### Throughput (20M messages, 8 symbols, best of 5)

| stage | M msgs/s | ns/msg |
|---|---:|---:|
| parse + decode | 166.1 | 6.0 |
| parse + full-depth book, all symbols | 26.8 | 37.3 |
| full simulator: all books + market maker on 1 symbol + GBDT on every update | 11.9 | 84.3 |

At these rates a full NASDAQ day (~400M messages) would take roughly 15 s to
book and 35 s to simulate, but see the caveats below.

### Per-component latency (ns)

| component | mean | p50 | p99 | p99.9 |
|---|---:|---:|---:|---:|
| parse + decode, single message | 11.2 | 0 | 42 | 42 |
| parse + decode, 64-message window | 5.9 | 5.9 | 7.8 | 12.4 |
| book update, single message | 80.5 | 42 | 184 | 250 |
| book update, 64-message window | 37.8 | 37.8 | 46.9 | 117.5 |
| feature extraction, single | 17.3 | 0 | 42 | 42 |
| GBDT (100 trees, depth 4), single eval | 203 | 208 | 250 | 333 |
| GBDT, 64-eval window | 184.5 | 181 | 231 | 298 |

How to read this:

* The timer is the arm64 virtual counter (`cntvct_el0`, `rdtsc` on x86). On the M4
  it reports 1 GHz, but the value advances in **~42 ns steps**, which
  `resolution_ns()` measures at startup. Anything faster than one step shows as
  0 or 42, so the single-message rows are quantised. The window rows time 64
  operations and divide by 64. They give a usable distribution for sub-step
  operations, at the cost of smoothing the tail.
* Each single-message measurement includes an `isb` serialization, which costs
  more than a parse. That is why single rows have higher means than window rows.
* The synthetic file has 8 symbols, so the whole book fits in L1/L2. A real day
  has ~8,000 symbols and millions of live orders, so book updates will see cache
  misses these numbers do not include.
* The GBDT speedup came from evaluating 16 trees at once with a branch-free
  traversal. Leaves loop to themselves, so every tree in a group takes the
  group's max depth with no branch per tree. It went from ~400 ns to ~185 ns.
  Sums are accumulated in tree order, so the output is bit-identical to the
  plain recursive walk (tested).

### Fidelity study: the profit disappears

The same passive market maker (join the touch with 100 shares on both sides, at
most ±1,000 shares, re-quote when the touch moves) runs on the same 5M-message
test file (seed 1, 4 symbols), under three fill models.

Net PnL by order latency:

| configuration | 1 µs | 20 µs | 100 µs | 500 µs |
|---|---:|---:|---:|---:|
| naive (fill on touch) | +$75,162 | +$77,876 | +$80,369 | +$80,699 |
| queue-aware | −$12,211 | −$13,596 | −$13,312 | −$13,456 |
| queue-aware + GBDT signal | +$11,910 | +$9,445 | +$11,965 | +$11,024 |

Detail at 1 µs:

| configuration | shares | markout 1 ms (¢/sh) | markout 1 s (¢/sh) | gross PnL | rebates | net PnL |
|---|---:|---:|---:|---:|---:|---:|
| naive | 34.1M | +0.811 | +0.030 | $7,030 | $68,132 | $75,162 |
| queue-aware | 13.0M | +0.636 | −0.295 | −$38,132 | $25,920 | −$12,211 |
| queue-aware + model | 4.1M | +0.748 | +0.059 | $3,669 | $8,240 | $11,910 |

Full table: [`results/fidelity.md`](results/fidelity.md). Reproduce with `tools/fidelity.py`.

What it shows:

* **Naive fills are free options.** Fill-on-touch gives the strategy 2.6× the
  volume, almost all as maker, and 90% of its "profit" is rebates. It fills
  every time the price touches, including the touches where the queue never
  reaches you.
* **Queue-aware fills are adversely selected.** Back of the queue, you fill
  mostly when the level is swept, which is when an informed trader is moving
  the price through you. The 1-second markout turns from +0.03¢ to −0.30¢ per
  share. Rebates no longer cover that, and the strategy loses money.
* **A signal brings some of it back.** Pulling the side the model predicts will
  be run over cuts volume by two thirds and brings the markout back positive.
  The threshold (0.1¢) was chosen on a separate validation file (seed 11,
  [`results/threshold_validation.txt`](results/threshold_validation.txt)), not
  on the test file. The model's out-of-sample R² is 0.079
  ([`results/train.txt`](results/train.txt)).
* **Latency barely matters here, and that is a weakness of the data.**
  Synthetic order arrivals have no competition for queue position, so being
  1 µs or 500 µs late changes little. On real data latency should matter
  much more. The naive model even gets *more* profitable with latency. I have not
  pinned down why; it is an artifact of fill-on-touch, not something to believe.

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
   sequence number, so the replaced order loses priority, as on NASDAQ. This is
   tested on hand-written messages, not yet on a real day.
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
8. **The data is synthetic.** The generator was built to have adverse
   selection, and its parameters (informed rate, noise, jump size) were chosen
   so that the effect is visible. The size of the naive-vs-queue gap is a
   property of that generator. The *direction* is the robust result, and it
   held in every regime of the calibration sweep.
9. **Determinism is checked on three toolchains, not proven in general.** The
   golden file was produced on macOS arm64 (Apple clang) and CI reproduces it
   bit for bit on Ubuntu x86-64 with GCC and with clang. Other compilers, or
   flags that allow FP contraction, could still diverge in the model path.
10. **Benchmarks are cache-friendly.** See the latency caveats above: 8 symbols
    is not 8,000.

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
