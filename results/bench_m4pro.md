input: data/synth_20m.itch (635.4 MB)

## Throughput (single core, best of 5)

| stage                                   | msgs/s (M) | ns/msg |
|---|---:|---:|
| parse + decode                          |      166.1 |    6.0 |
| parse + full-depth book, all symbols    |       26.8 |   37.3 |
| full simulator: all books + MM on 1 + model |       11.9 |   84.3 |

messages=20000022  books=9  live orders at end=248  sim fills=75854

model: 100 trees, 6 features

## Per-message latency (ns)

Counter: 1.000 ns/tick, real resolution 42.0 ns, read overhead (p50) 0 ticks (subtracted).
Single-message rows are quantised to the resolution; window rows divide a 64-operation window by 64.

| component                          |      samples |     mean |      p50 |      p99 |    p99.9 |       max |
|---|---:|---:|---:|---:|---:|---:|
| parse + decode                     |     20000022 |     11.2 |      0.0 |     42.0 |     42.0 |    9559.0 |
| parse + decode (64-msg window)     |       312500 |      5.9 |      5.9 |      7.8 |     12.4 |     301.1 |
| book update (A/F/E/C/X/D/U)        |     19917856 |     80.5 |     42.0 |    184.0 |    250.0 |   40476.0 |
| book update (64-msg window)        |       311216 |     37.8 |     37.8 |     46.9 |    117.5 |    1878.7 |
| feature extraction                 |     19908859 |     17.3 |      0.0 |     42.0 |     42.0 |   16500.0 |
| GBDT inference                     |      4000000 |    203.3 |    208.0 |    250.0 |    333.0 |  132338.0 |
| GBDT inference (64-eval window)    |        62500 |    184.5 |    181.0 |    231.0 |    298.0 |     424.1 |
