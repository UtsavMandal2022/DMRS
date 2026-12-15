# Fill model

The simulated exchange (`src/exchange.cpp`) never changes the historical book.
It watches the stream of `BookEvent`s that the L3 book emits after applying each
ITCH message, and decides from that stream when, and how much of, each simulated
order would have traded. Two models are provided so their results can be
compared on the same strategy and the same data.

## Timeline and latency

```
strategy decides at t ──order_latency (+ jitter)──▶ order reaches engine at t+L
engine fills/acks at T ──ack_latency──────────────▶ strategy learns at T+A
```

* `order_latency_ns` covers market-data delay, strategy compute and the wire in
  one number. The strategy sees each market message the instant it is
  published, so all of the delay is charged to the order path.
* `latency_jitter_ns` adds a uniform `[0, jitter]` delay per order, drawn from a
  seeded xoshiro256** RNG, so jittered runs are still reproducible.
* Cancels travel with the same latency as new orders. A cancel that reaches the
  engine after the order has filled gets a `CancelReject`; the fill stands.
* All simulator events (order arrival, cancel arrival, notifications) sit in a
  priority queue keyed by `(time, sequence)`. When a simulator event and a
  market message have the **same timestamp, the market message goes first**.
  That is the conservative choice: the market moves before we can react.

## Naive model ("fill on touch")

What many backtests do.

* A resting buy fills **in full**, at its own price, as soon as the market
  trades at or below its price, or the best ask drops to or below it. The same
  rule, mirrored, applies to sells.
* No queue and no partial fills. Every touch is a full fill.
* An order that is marketable on arrival fills in full at the opposite best
  price as a taker, whatever the size shown there.

## Queue-aware model

* **Joining.** On arrival the order first takes any opposite liquidity it
  crosses, level by level, up to its limit price, paying the taker fee. Whatever
  is left rests at the **back of the queue**:
  `queue_ahead` = the visible shares at its price at that moment, and
  `arrival_seq` = the book's next order sequence number. Book orders with a
  lower sequence number were there before us.
* **Moving up.** An execution, partial cancel or delete of an order *ahead of
  us* (seq < arrival_seq, same side, same price) reduces `queue_ahead`.
  Cancels of orders behind us do not help us.
* **Being filled.** A resting order becomes a fill candidate when:
  1. an execution at our price hits an order that arrived **after** us. By
     price-time priority the aggressor must have reached us first;
  2. an execution happens at a price **worse** than ours (the market traded
     through us);
  3. a new opposite order arrives **priced through** our price. In reality it
     would have matched us instead of resting.
* **Sharing.** Candidates of one event are ordered by price, then by
  arrival_seq, and share the event's quantity. That gives partial fills when
  the aggressor was smaller than our order.
* **Hidden executions** (`P` messages) are ignored by default
  (`hidden_trades_fill = false`). NASDAQ gives displayed orders priority, so a
  hidden fill at our price suggests the displayed queue was exhausted, but
  midpoint and pegged executions make the side and price of `P` an unreliable
  signal.

## Fees and PnL

* Maker rebate $0.0020/share, taker fee $0.0030/share (configurable).
* Cash, fees and positions are integers in $0.0001 units, so PnL is exact and
  takes part in the determinism hash. The reported PnL marks the final position
  at the last mid.
* **Markouts** measure adverse selection: for each fill, the signed mid move
  `h` nanoseconds later (1 ms, 100 ms and 1 s by default), in cents per share.
  Positive is good for us. A fill model that hides adverse selection shows good
  short markouts and an implausibly profitable strategy.

## Known simplifications

These are listed in full in the README under "Where this simulator is wrong".
The most important one: simulated orders do **not** deplete historical
liquidity. A simulated taker order that "takes" 300 shares leaves those 300
shares in the book, where historical orders still trade against them, and a
simulated order that should have been at the front of a queue does not push
historical orders back.
