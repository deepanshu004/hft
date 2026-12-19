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

## Round 2a — L2 first attempt (DISCARDED): flat, cache-friendly order book

> **Discarded and reverted.** This was the first thing tried under the "L2" label; it was a
> near-null latency result (below) because Round 1 had already taken the book cache-warm, so the
> change was reverted (`order_book` is back to the committed `std::map`/`std::list`). Kept here as
> a recorded dead end. L2 was then redefined as the async output pipeline — see Round 2b, which is
> the adopted L2.

**Hypothesis.** The `std::map<price,Level>` / `std::list<order>` book causes the tail and the
burst stall via tree-node + list-node allocation and pointer-chasing; a flat structure takes
book_update p50 417→~50 ns and collapses p99.9 / max.

**Change.** Each side is now one contiguous `std::vector` of *aggregated* levels `{price,total,
count}`, kept sorted ascending; per-order detail moves to the id-keyed index. No per-order node,
no per-level tree node; the vectors are reserved once (no per-tick allocation); best-of-book is
O(1) (a vector end); `apply` is a binary search over contiguous memory. Deliberately **not** a
direct-mapped price array: on this 5-paise sparse grid that would be ~80 % empty and ~0.5 MB/book,
evicting cache — the sorted vector keeps the whole hot book in a few KB (L1-resident).

**Measured** (A18, same command, same session; A/B against the map book, 4× flat runs; ns):

| book_update | L1 map/list | L2 flat |
|---|---|---|
| p50 | 83 | **83** (no change) |
| p99 | 209 | 208–250 |
| p99.9 | 1,166 | **750–958** |
| max | 968,833 | 1.2–1.9 M (noise) |

tick_to_trade p50 36,541 → 36,792 (unchanged — fsync-bound). compute path p50 374 → 374 ns.

**Finding — a near-null result, recorded as required.**
1. **No p50 win.** book_update p50 is **83 ns on both.** book_update is one interval between two
   `mono_ns()` reads; at the median the op is a cache-warm find/binary-search of a few ns, so we
   are measuring the *clock*, not the book. The hypothesised 417→50 ns was relative to **Round 0**.
2. **L1 had already captured it.** book_update fell 417→83 ns between Round 0 and L1 even though
   L1 only changed the journal. The mechanism is almost certainly **cache residency**: Round 0's
   per-tick 3.9 ms `F_FULLFSYNC` evicted the book between ticks (cold-cache 417 ns); moving
   durability to a background thread keeps it warm. The book's big win was a *side effect of the
   durability fix*, not the data structure.
3. **Modest tail win.** L2 p99.9 ~850 ns vs 1,166 ns (~25 % lower, consistent across 4 runs) — the
   allocation-free contiguous layout does trim the tail.
4. **max is noise.** Both ~1–2 ms single-sample outliers (first-touch faults on the reserved
   buffers / E-core preemption during the 100k/s burst), not the structure. Unpinned heterogeneous
   cores make max unreliable here (see the machine caveat).

**Verdict.** L2 is a **robustness / code-quality change** — allocation-free, O(1) best-of-book,
L1-resident — with a **modest p99.9 improvement, not the dramatic p50 win** the Round-0-relative
hypothesis implied, because L1 already took the book cache-warm. Correctness unchanged: **25/25
release + ASan/UBSan**, deterministic output identical (reconstruction / full_run). This sharpens
L3: book micro-opt has hit diminishing returns; the remaining compute cost is **measurement
overhead itself** (the `mono_ns()` reads), so TSC/`mach_absolute_time` timestamping and busy-poll
are the real L3 levers.

## Round 2b — L2 (adopted): async output pipeline (LMAX Disruptor)

**Hypothesis.** Round 1 showed tick-to-trade is **durability-bound**: the engine thread blocks
~38 µs on `wait_durable()` before it can send, and processes zero ticks while it waits. A single
order cannot reach the wire faster than one `fsync` (durable-before-send is mandatory) — so the
win is not single-order latency but **getting the fsync and the network off the engine thread**:
free the engine to keep deciding, raise the sustainable throughput, and stop the tail from
collapsing when orders arrive faster than one-per-fsync.

**Change.** An LMAX-Disruptor-style async output path (opt-in via `set_output_pipeline`; L1
synchronous path stays the default, so Driver 1 determinism and every existing test are
unchanged). New `pipeline/` module: a cache-line-padded `Sequence`, a preallocated SPSC ring,
and a multicast ring — all lock-free, allocation-free after construction. `AsyncOutputPipeline`
wires one producer (the engine thread) to two busy-spinning consumers:
- **Journal thread** — drains the ring, writes the batch, issues **one** `fsync` (adaptive group
  commit: the batch is however much has arrived), then advances an **atomic durability
  watermark** (its own ring cursor).
- **Network sender** — transmits each order only once the watermark has passed it. Durable-
  before-send is enforced by the sender gating on the journal cursor — correct by construction,
  not by a second barrier.

The engine calls `publish()` and returns; business state (OMS/risk/portfolio) stays single-writer
on the engine thread. In-flight (published-but-unfilled) orders are **reserved** against the
position limit so racing ahead of fills cannot over-trade a limit the synchronous path respected;
the reservation is released on fill/cancel/reject. Consumers busy-spin (never sleep) — the HFT
trade of a dedicated core for low, predictable latency.

The **inbound** report path is lock-free too: the engine's report queue is now a preallocated SPSC
ring (was a `std::deque`), so the ingress/sender thread hands execution reports to the engine with
no mutex and no per-report allocation, and `pump()` on the engine thread is the sole consumer and
sole mutator of state. So in L2 the whole engine is lock-free and allocation-free on both the
inbound and outbound paths.

**Measured** (`make pipeline-bench`; A18 Pro; 20k orders/scenario; identical workload, race-free;
representative run, ns unless stated — tails are noisy on these unpinned heterogeneous cores):

| scenario | metric | L1 (sync barrier) | L2 (pipeline) |
|---|---|---|---|
| **flood** (all at t0) | throughput | 41k orders/s | **239k orders/s (5.8×)** |
| | tick_to_wire p99.9 | 482 ms | **84 ms** |
| | engine busy / group | 40,000 | **166 (244× less)** |
| | fsyncs | ~10k | **5 (4000 orders/fsync)** |
| **paced 100 µs** (sustainable) | tick_to_wire p50 | **36,000** | 73,000 |
| | tick_to_wire p99.9 | **400,000** | 718,000 |
| | engine busy / group | 36,000 | **542 (66× less)** |
| **paced 50 µs** (aggressive) | tick_to_wire p50 | 40,000 | 62,000 |
| | tick_to_wire p99.9 | 46,000,000 | **332,000 (140× lower)** |
| | throughput | 37k orders/s | **40k orders/s** |

**Finding — honest, three-sided.**
1. **Engine decoupling achieved decisively.** The engine thread's time per order group drops from
   ~38 µs (blocked on fsync) to a few hundred ns (just the publishes) — **66–304× less** engine
   occupancy, consistently. This is the stated goal of L2 and it lands.
2. **Throughput and tail under load are much better.** Group commit amortizes thousands of orders
   into one fsync (vs L1's ~one-per-order), so L2 sustains ~5.8× the throughput and, when orders
   arrive faster than one-per-fsync, L1's tail collapses to tens of ms while L2 stays sub-ms
   (140× better p99.9 at the aggressive pace). L1 couples the arrival rate to the fsync latency;
   L2 does not.
3. **No free lunch on single-order latency — and we do not pretend otherwise.** At a *comfortably
   sustainable* rate L2's median tick_to_wire is slightly **higher** (73 vs 36 µs): L2 pays one
   fsync **plus** a cross-thread handoff, where L1 pays just the fsync on one thread. Durable-
   before-send means neither can beat one fsync. Per the brief, tick-to-wire keeps the **same
   measurement boundary** as L1's old tick-to-trade (tick arrival → order on the wire); the new
   `tick_to_decision` metric is reported **separately** and never relabelled as tick-to-trade.

**Verdict.** L2 is adopted as the async output pipeline. It trades a few tens of µs of median
latency for a nearly-free engine thread, ~6× throughput headroom, and a tail that survives bursts
— the right trade for a system whose L1 floor is the fsync, not the compute. Correctness unchanged:
**29/29 release + ASan/UBSan** (new `ring_test`, `pipeline_test`, `engine_l2_test`,
`report_ingress_test`); durable-before-send proven directly; the lock-free SPSC inbound ring proven
cross-thread; the journal replays to rebuild exact state; L1 path and Driver 1 determinism untouched
(L2 is opt-in).

## Round 3 — L3 (adopted): mmap journal + send-immediately

**Hypothesis.** Round 1 established the floor: tick-to-trade is **durability-bound** at one
`fsync` (~37 µs), and L2 confirmed a single order cannot beat one fsync while durable-before-send
holds. The only way below the fsync floor is the one Round 1 named explicitly — **relax durability
to asynchronous** and accept a bounded sent-but-not-yet-device-durable window. If the journal
append becomes a `memcpy` into a memory-mapped file (~100 ns, no syscall) and the order is sent
*immediately* (no durability gate), order-to-send should drop from tens of µs to the sub-µs
compute floor, with device durability batched on a background thread and the power-loss window
closed by exchange reconciliation.

**Change.** An mmap output path (opt-in via `set_mmap_pipeline`; L1/L2 unchanged and still the
defaults, so every existing test and Driver 1 determinism are untouched):
1. **`MmapJournal`** — a preallocated file (macOS `fcntl(F_PREALLOCATE)` + `ftruncate`;
   `posix_fallocate` on Linux) mapped `MAP_SHARED`. `append()` is `memcpy` of a magic-framed
   record + an atomic bump of a page-cache watermark: **no `write()`/`fsync` syscall, no lock, no
   allocation.** Replay stops at the magic (the preallocated tail is zero-filled, so plain EOF
   can't terminate it).
2. **Async durability thread** — owned by the journal, best-effort pinned, `msync(MS_ASYNC)` in
   batches (every few ms or every N bytes), publishing a second *synced* watermark. Never on the
   order path.
3. **`MmapOutputPipeline`** — the engine thread write-aheads the event (memcpy) then hands the
   order to a lock-free SPSC ring; a **sender thread transmits immediately, with no durability
   gate** (unlike L2). The order is page-cache durable before it is sent.
4. **Deterministic ClOrdIds** — `engine_id` (high 16 bits) + monotonic counter (low 48), so every
   order is identifiable and reproducible after a restart and two engines never collide.
5. **Order-level exchange reconciliation** — after replay, any order live at the venue (an Order
   Mass Status response) but absent from the journal is re-adopted by ClOrdId (recreated, marked
   sent, counted in-flight, never resent). This is the backstop that makes the weaker durability
   safe. (The FIX logon/ResendRequest *wire protocol* is out of scope — this project has no FIX
   stack — so the status set is supplied at the port boundary, modeled on the existing TCP-2
   `QueryMessage`.)

**Durability contract — the deliberate trade.** L1/L2 are *fsync-before-send* (survive power
loss). L3 is *page-cache-before-send*: an order survives a **process crash** (the kernel still
flushes the dirty page) but a **power loss / kernel panic** can lose the un-`msync`'d tail. That
window is closed on restart by reconciliation. This is weaker than L1/L2 — stated plainly, chosen
on purpose, as Round 1 predicted.

**Measured** (`make pipeline-bench`; A18 Pro; 20k orders/scenario; identical workload, race-free;
representative run, ns unless stated — tails noisy on these unpinned heterogeneous cores):

*Journal append, before vs after (100k appends, isolated from send):*

| mechanism | mean | p50 | p99 |
|---|---|---|---|
| baseline `FileJournal` (write + `F_FULLFSYNC`) | ~3,950,000 | 3,992,042 | 6,711,458 |
| L1 `AsyncJournal` (enqueue under mutex) | 94 | 42 | 125 |
| **L3 `MmapJournal` (memcpy + atomic)** | **51.8** | **41** | **42** |

*Order-to-send, L1 vs L2 vs L3 (same arrival boundary as the old tick-to-trade):*

| scenario | metric | L1 (sync) | L2 (gated) | L3 (mmap) |
|---|---|---|---|---|
| **paced 100 µs** (sustainable) | tick_to_wire p50 | 39,208 | 75,792 | **333** |
| | tick_to_wire p99.9 | 8,782,333 | 6,465,333 | **3,891,417** |
| | engine busy / group | 39,042 | 542 | **292** |
| **paced 50 µs** (aggressive) | tick_to_wire p50 | 593,667 | 68,334 | **750** |
| | tick_to_wire p99.9 | 46,035,292 | **1,987,625** | 9,472,750 |
| **flood** (all at t0) | throughput | 48k/s | 187k/s | **3.5M/s** |
| | tick_to_wire p50 | 217,608,459 | 89,582,625 | **2,819,250** |

**Finding — honest, four-sided.**
1. **Append hits the target.** mmap append is **~52 ns mean (p50 41)** — below the ~100 ns goal,
   ~750× under L1's enqueue+fsync barrier and ~76,000× under the synchronous baseline. The fsync
   is gone from the order path entirely.
2. **Order-to-send collapses to the compute floor.** At a sustainable rate L3's median tick_to_wire
   is **333 ns vs L1's 39 µs (~118×)** and L2's 76 µs — because nothing waits for durability. This
   is the sub-µs the fsync floor forbade, and it is only reachable by relaxing durability.
3. **Throughput is in a different class** (3.5M vs 48k orders/s under flood): the engine never
   blocks and the sender is the only serializer.
4. **No free lunch — two honest costs.** (a) **Weaker durability:** page-cache-before-send, not
   device-before-send; a power loss can lose the un-synced tail, recovered via reconciliation, not
   the journal alone. (b) **Worse extreme tail under sustained overload:** at the aggressive pace
   L3's tick_to_wire p99.9 (9.5 ms) is *higher* than L2's (2.0 ms) — L2's durability gate paces the
   sender and smooths bursts, L3's ungated sender lets a burst pile up on the single link (and
   these unpinned P/E cores add jitter). Median wins by orders of magnitude; the far tail is the
   price.

**Verdict.** L3 is adopted as the mmap + send-immediately path — the deliberate durability
relaxation Round 1 identified as the only way past the fsync floor, with reconciliation as the
safety net. It is the right trade where median order-to-send and append cost dominate; where the
worst-case tail or power-loss durability matters more, L2 (durable-before-send) remains the choice,
and both stay in the tree, opt-in. Correctness: **32/32 release + ASan/UBSan** (new
`mmap_journal_test`, `engine_l3_test`, `order_reconciliation_test`); mmap replay rebuilds exact
state and stops at the zero tail; reconciliation re-adopts a lost-send order by ClOrdId; L1/L2 and
Driver 1 determinism untouched (L3 is opt-in).

### L3-inline variant — send on the engine thread (no sender thread / ring)

**Hypothesis.** The async L3 tail (p99.9 up to ~9 ms) is not durability and not compute — it is the
**cross-thread handoff**: when the sender thread goes idle between arrivals it is descheduled, and a
tail order waits a full OS wakeup (decomposition: at p99.9 the engine side is ~14 µs, the send ~0,
so ~500 µs is the order sitting in the ring waiting for the sender to be scheduled). Removing the
handoff — send on the engine thread right after the memcpy, no ring, no sender — should collapse
that tail to the engine's own latency.

**Change.** `MmapOutputPipeline` gains an opt-in `inline_send` mode: `publish_order` does the
write-ahead memcpy and then calls `link.send()` **on the engine thread**; no SPSC ring, no sender
thread. Write-ahead still holds (memcpy precedes send, same thread). The msync thread and the
durability contract are unchanged.

**Measured** (`make pipeline-bench`; ns):

| scenario | metric | L1 | L2 | L3 async | **L3 inline** |
|---|---|---|---|---|---|
| **paced 100 µs** | tick_to_wire p50 | 37,583 | 74,583 | 375 | **167** |
| | tick_to_wire p99 | 142,458 | 161,083 | 1,040,041 | **20,667** |
| | tick_to_wire p99.9 | 232,667 | 452,125 | 8,937,000 | **169,708** |
| **paced 50 µs** | tick_to_wire p99.9 | 11,434,125 | 1,912,375 | 1,533,041 | **208,417** |

**Finding.** Removing the handoff did exactly what the decomposition predicted: **p99.9 drops ~50×
vs async L3** (170 µs vs 8.9 ms at the sustainable pace) and inline has the **best tail of all four
modes** at the aggressive pace (208 µs vs L2's 1.9 ms, L1's 11.4 ms). The residual ~170–210 µs tail
is *not* a handoff any more — it is the **engine thread itself** being descheduled while it
busy-waits through the idle inter-arrival gap on these unpinned P/E cores (the jitter moved from the
sender onto the engine). Pinning the engine + prefaulting the mmap would shrink it further; in the
flood scenario (no idle gaps) the engine never sleeps and the tail is far tighter.

**The catch (honest).** Inline makes the engine **block on the send**. This result is this good only
because the benchmark link is non-blocking (a stub; Driver 1's in-process link behaves the same). On
a real **blocking** TCP socket a full send buffer would stall the whole decision loop — so inline is
the right choice for an in-process or non-blocking / kernel-bypass link, while the async sender (or
an inline-fast-path + overflow-queue hybrid) is what keeps the engine safe on a blocking socket.

**Verdict.** `inline_send` adopted as an opt-in L3 sub-mode, for cheap/non-blocking links. Correctness
unchanged: **33/33 release + ASan/UBSan** (new `mmap_inline_test` proves inline sends synchronously,
in order, with write-ahead monotonic before each send, and lossless mmap replay).

## Appendix — the original plan, preserved (what we set out to do vs. what happened)

> This is the plan written *before* the optimization phase, kept here verbatim so the record
> shows how the hypotheses held up. All three rounds have since been executed and measured
> above; the notes below say where reality diverged from the plan. Each round was run the same
> way — hypothesis → change → measured result, dead ends included, risk in the path, same
> machine, same command.

- **L1 — durability off the hot path.** Hypothesis: the fsync, not the logic, is the cost.
  Change: group-commit / background journal thread; the hot path enqueues and crosses a
  durability barrier before send, instead of a per-order `F_FULLFSYNC`. Expected: tick-to-trade
  collapses from ~7.7 ms to the tens-of-µs range (bounded by book + send). Biggest single win.
- **L2 — flat, cache-friendly order book.** Hypothesis: `std::map`/`std::list` cause the tail and
  the 10.7 ms burst stall via pointer-chasing and allocation. Change: flat array indexed by
  price level (SoA), preallocated, no per-tick allocation. Expected: book_update p50 417→~50 ns,
  p99.9 and max collapse. **Explored then DISCARDED — see Round 2a. Outcome: p50 unchanged (83 ns,
  timer-overhead floor); p99.9 ~25 % lower; max noise-bound. L1 had already captured the book's
  cache win, so this was a near-null latency result; reverted. L2 was redefined as the async output
  pipeline — see Round 2b (adopted).**
- **L3 — micro-architecture (original plan).** Hypothesis: once L1/L2 land, the remaining cost is
  queueing, cache and measurement overhead. Change: busy-poll the report path (drop the deque),
  cache-line alignment / false-sharing fixes, batch processing, TSC/`mach_absolute_time`
  timestamping, P-core affinity where macOS permits. **Partly folded into L2** (the inbound report
  path is already a busy-poll lock-free SPSC ring; consumers busy-spin; cursors are cache-line
  isolated). **Redefined for the adopted L3** below: the one lever Round 1 said actually moves the
  p50 is relaxing durability, so L3 became the mmap journal + send-immediately path — see Round 3.

## Why p99.9 and max, not the mean

A trade is a race. The median tells you the typical case; the **tail** tells you how often you
arrive too late to win (or get picked off). The 24.4 ms max means at least one tick was 24 ms
late — on a real feed that is a missed trade or an adverse fill, and the mean would hide it
entirely behind a million fast ticks. We optimize the tail.
