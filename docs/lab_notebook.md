# Lab Notebook — 5.5 Race your own engine

Tick-to-trade latency on **Driver 1** (in-process, single-thread, seeded, full-speed replay
of the 1,000,000-message standard stream). Reproduce with `make bench`. Risk stays in the
path for every round. We report p50/p99/p99.9/max **by stage**; the mean is deliberately
ignored (see note at the end).

## Machine

- Apple A18 Pro, arm64 — 6 cores (2 performance + 4 efficiency), 8 GB RAM
- 128-byte cache line, 16 KB pages, L1d 64 KB, L2 4 MB, macOS 26, Apple clang 21, C++20
- Caveat: heterogeneous P/E cores and macOS's advisory-only thread affinity mean tail latency
  is noisier here than on a pinned Linux box; absolute numbers are for *relative* comparison
  across rounds on this machine, exactly as the brief intends.

## Round 0 — Baseline (tag `baseline`)

Deliberately correctness-first, un-optimized C++: `std::map`/`std::list` order book,
per-order **synchronous `F_FULLFSYNC`** write-ahead, in-process report round-trip through a
`std::deque`.

All figures in **nanoseconds**. `n` = samples.

| Stage | n | p50 | p99 | p99.9 | max |
|---|---|---|---|---|---|
| feed_decode | 1,000,000 | 42 | 84 | 209 | 61,709 |
| book_update | 1,000,000 | 417 | 3,625 | 7,417 | 10,701,167 |
| strategy | 1,000,000 | 42 | 125 | 375 | 92,750 |
| risk | 2,514 | 83 | 750 | 1,750 | 16,083 |
| journal_write | 2,200 | 3,912,125 | 4,979,750 | 10,212,417 | 16,450,458 |
| order_send | 2,200 | 3,208 | 18,208 | 60,417 | 3,867,375 |
| **tick_to_trade** | 1,257 | **7,656,167** | 9,786,208 | 15,945,042 | 24,428,375 |

Run context: 1,201 ground-truth opportunities, 2,200 orders sent (~1,257 order-producing
ticks; risk admitted 2,200 of 2,514 leg attempts — the rest hit the order-rate limiter).

### What dominates

1. **`journal_write` — the synchronous write-ahead `F_FULLFSYNC` — is ~99% of tick-to-trade.**
   ~3.9 ms per order × two legs ≈ the full 7.66 ms median. This is the correct exactly-once
   behaviour (durable before send) implemented the naive way. It is the whole ballgame.
2. **The `std::map` order book is the next wall.** Median book apply is sub-µs (417 ns) but the
   tail is ugly: p99.9 7.4 µs and a **10.7 ms max** stall — a std::map rebalance / allocation
   during the 100k/s opening burst. Invisible in the mean, lethal at the open (cf. the 09:15
   incident in 5.8).
3. **Everything else is already sub-µs** at the median: feed_decode 42 ns, strategy 42 ns,
   risk 83 ns. These are not the problem at baseline. (feed_decode here is the sequence check
   only — Driver 1 passes typed messages in-process; byte decode is a Driver 2 cost.)
4. `order_send` 3.2 µs median is the in-process matching + report round-trip through the deque;
   its 3.87 ms max is a scheduler/alloc outlier.

## Planned rounds (hypotheses — to be measured in the optimization phase)

> Each round: hypothesis → change → measured result, including the dead ends. Risk stays in
> the path. Same machine, same command.

- **L1 — durability off the hot path.** Hypothesis: the fsync, not the logic, is the cost.
  Change: group-commit / background journal thread; the hot path enqueues and crosses a
  durability barrier before send, instead of a per-order `F_FULLFSYNC`. Expected: tick-to-trade
  collapses from ~7.7 ms to the tens-of-µs range (bounded by book + send). Biggest single win.
- **L2 — flat, cache-friendly order book.** Hypothesis: `std::map`/`std::list` cause the tail and
  the 10.7 ms burst stall via pointer-chasing and allocation. Change: flat array indexed by
  price level (SoA), preallocated, no per-tick allocation. Expected: book_update p50 417→~50 ns,
  p99.9 and max collapse.
- **L3 — micro-architecture.** Hypothesis: once L1/L2 land, the remaining cost is queueing,
  cache and measurement overhead. Change: busy-poll the report path (drop the deque),
  **128-byte** cache-line alignment / false-sharing fixes, batch processing, TSC/`mach_absolute_time`
  timestamping (the `mono_ns()` calls themselves cost ~20-40 ns each), P-core affinity where
  macOS permits. Expected: shave the remaining µs and tighten the tails.

## Why p99.9 and max, not the mean

A trade is a race. The median tells you the typical case; the **tail** tells you how often you
arrive too late to win (or get picked off). The 24.4 ms max means at least one tick was 24 ms
late — on a real feed that is a missed trade or an adverse fill, and the mean would hide it
entirely behind a million fast ticks. We optimize the tail.
