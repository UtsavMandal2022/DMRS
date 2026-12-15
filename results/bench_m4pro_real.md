input: data/07302019.NASDAQ_ITCH50 (8661.7 MB)

## Throughput (single core, best of 2)

| stage                                   | msgs/s (M) | ns/msg |
|---|---:|---:|
| parse + decode                          |      130.9 |    7.6 |
| parse + full-depth book, all symbols    |       12.7 |   78.7 |
| full simulator: all books + MM on 1 + model |        9.0 |  111.1 |

messages=282229684  books=8850  live orders at end=0  sim fills=9355

model: 100 trees, 6 features

## Per-message latency (ns)

Counter: 1.000 ns/tick, real resolution 42.0 ns, read overhead (p50) 0 ticks (subtracted).
Single-message rows are quantised to the resolution; window rows divide a 64-operation window by 64.

| component                          |      samples |     mean |      p50 |      p99 |    p99.9 |       max |
|---|---:|---:|---:|---:|---:|---:|
| parse + decode                     |    282229684 |     12.1 |      0.0 |     42.0 |    208.0 | 3865298.0 |
| parse + decode (64-msg window)     |      4409838 |      5.7 |      5.9 |      7.8 |     20.2 |   12788.0 |
| book update (A/F/E/C/X/D/U)        |    276789789 |    152.5 |    125.0 |    500.0 |   1000.0 | 4872795.0 |
| book update (64-msg window)        |      4324840 |     82.9 |     76.5 |    179.0 |    700.0 |  103801.1 |
| feature extraction                 |    276645847 |     27.7 |     41.0 |    209.0 |    334.0 | 13489020.0 |
| GBDT inference                     |      4000000 |    203.8 |    208.0 |    250.0 |   2333.0 | 1069991.0 |
| GBDT inference (64-eval window)    |        62500 |    180.8 |    179.0 |    225.0 |    338.0 |   10840.7 |
