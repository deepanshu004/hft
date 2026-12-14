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

## Round 1 — L1: durability off the hot path (`make bench`)

**Hypothesis.** The per-order synchronous `F_FULLFSYNC` is ~99% of tick-to-trade; the logic is
already fast. Moving durability off the critical path (while keeping durable-before-send)
should collapse it.

**Change.** Three things, all preserving strict write-ahead and exactly-once:
1. Batch both arbitrage legs into **one** durability barrier per tick (2 fsyncs → 1).
2. A **background group-commit journal** (`AsyncJournal`): `append()` only enqueues; a journal
   thread writes the batch and issues one `fsync`; `wait_durable()` blocks past the barrier.
   The `write()` leaves the hot path entirely.
3. Swap `F_FULLFSYNC` (flush through the drive cache to the platter, ~ms) for `fsync`
   (durable to the OS/device). A deliberate, documented durability trade: survives a
   process/OS crash, not necessarily a power loss. Write-ahead is unchanged — only the
   strength of "durable" is.

**Measured** (same machine, same command; nanoseconds unless stated):

| | Round 0 baseline | L1 |
|---|---|---|
| durability barrier p50 | 3,912,125 (per-leg) | **38,500** |
| tick_to_trade p50 | 7,656,167 (**7.66 ms**) | **39,792 (~40 µs)** |
| tick_to_trade p99.9 | 15,945,042 | **184,875 (~185 µs)** |
| tick_to_trade max | 24,428,375 | 452,709 |

**~190× on p50.** Per-stage at L1: feed_decode ~0, book_update p50 83 / max 966µs,
strategy ~0, risk ~0, order_send p50 250, journal_write p50 38,500. **Compute path
(decode+book+strategy+risk+send) p50 = 333 ns.**

**Dead end (recorded, as required).** Group commit while *keeping* `F_FULLFSYNC` only reached
~3.7 ms (the 2× from batching). The fsync *primitive*, not the batching, is the dominant
lever — the platter-flush cost is irreducible per barrier.

**What this tells us — the durability floor.** Tick-to-trade is now **durability-bound**: the
~38 µs `fsync` barrier dwarfs the 333 ns of actual compute. No amount of book/compute
optimization moves the p50 below the fsync. To go lower you must either relax durability to
asynchronous (accept a bounded sent-but-not-durable window on power loss) or change the
hardware (NVMe / persistent memory / battery-backed cache). This is the real-vs-folklore line
for 5.7, and it directly informs whether Brindco should chase single-digit µs at all.

So **L2 and L3 target the 333 ns compute path and the tails/throughput** (e.g. book_update's
966 µs burst max), which is what matters once durability is relaxed or offloaded — not the p50
fsync floor. Correctness unchanged: 25/25 green, release + ASan/UBSan; exactly-once holds
(OrderSent is durable before any order leaves, now via the group-commit barrier).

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
