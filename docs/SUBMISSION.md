# Brindco EMSX — Case Submission

**An in-house execution management system and trading engine.**
Deepanshu Chahal · Brindco MTS Case Assignment

This document covers **Part A (the safe path)** and **Part C (the fast path)**. The engine
itself (**Part B**) is the accompanying code repository; §B below is a one-page map of it and
of the evidence that it is correct. The full 5.5 experiment log is `docs/lab_notebook.md`;
the design of record is `docs/ARCHITECTURE.md`.

---

## Executive summary

We were asked to build one trading engine and to earn trust in it twice: first that it is
**safe** — correct when the network, the process, or the day goes wrong — and then that it is
**fast**, with the speed *measured* rather than asserted. This is the shape of the whole
submission.

**The safe path.** One thread owns all mutable state (order book, orders, positions, risk)
and is the only thing that may change it; every input — market data, execution reports,
timers, commands — is funnelled into a single queue and processed one event at a time. I/O
lives on separate edge threads that hand off over lock-free queues. This one decision buys
determinism, lock-free hot paths, and a risk check that *cannot be bypassed*, because nothing
reaches the exchange except through the writer, and the writer always runs risk first. On top
of it we built exactly-once order submission (a journaled idempotency key plus write-ahead,
resolved after a crash by **querying** the exchange, never by a blind resend), a six-check
fail-closed risk gate, a kill switch, end-of-day reconciliation, and rebuild-from-the-log
recovery. Correctness is proven, not claimed: an in-process deterministic driver replays a
one-million-message day and a suite of **33 tests** — crash mid-order, duplicate and
out-of-order reports, a dropped-packet gap, a reconciliation break — all green under
AddressSanitizer and UBSan.

**The fast path.** We measured tick-to-trade on that same engine and then optimised it in
three rounds, keeping every experiment — including the dead ends. The baseline was **7.66 ms**
at the median, and it was a single thing: a synchronous per-order disk-flush was ~99% of it.
Moving durability off the hot path (L1) cut tick-to-trade to **~40 µs — about 190×** — and
revealed the real floor: the engine is *durability-bound*, not compute-bound. Our actual
decision logic runs in **~300 ns**. L2 (an async output pipeline) and L3 (a memory-mapped
journal with send-immediately) then drove engine occupancy down to **167–292 ns** and
throughput up to millions of orders/second, at explicit, documented trade-offs in durability
and tail latency.

**What it means for Brindco.** Because our engine already decides in a few hundred nanoseconds,
the rival study (5.6) shows we sit **~49 µs ahead** of a plausible 50 µs competitor — we could
*add* that much delay before speed costs us a single trade. More importantly, the capture curve
is only steep in a microsecond-wide band around a dead heat, and that only matters for
strategies whose opportunities live for microseconds. Brindco's book is daily-to-intraday: its
opportunities live for minutes. **The engine should be fast enough to be safe and cheap to run,
and Brindco should not enter the HFT arms race (colocation, FPGA, kernel-bypass) for its core
strategies.** Speed is worth buying only for a deliberately latency-sensitive sleeve, and even
then this study prices the exact budget.

---

# Part A — The safe path (design)

## A.0 What the engine does, and the three ideas it rests on

The engine runs a **cash–futures arbitrage**: it watches a stock and its future, and when the
basis (future − stock) strays far enough from fair value it sends **two orders, one per leg**,
to capture the spread. That is deliberately a simple, well-understood strategy — the case is
about the *engine*, not the alpha. Everything below is what it takes to run even this simple
strategy without losing money to a bug, a disconnect, or a crash.

Three load-bearing design decisions carry the rest:

**(a) Hybrid single writer.** One thread owns *all* mutable state and is its only mutator.
Market data, execution reports, timers and control commands are all serialized into one inbound
queue and drained one event at a time. I/O (network ingress, journal flush) runs on separate
edge threads that hand work across lock-free single-producer/single-consumer queues. "Hybrid" =
single-writer for *state*, multi-threaded for *I/O*. The consequences are the backbone of the
safe path: **determinism** (same inputs → same outputs, bit for bit), **no locks on the hot
path** (so tails are predictable), and **risk that cannot be bypassed** — the only route to the
gateway runs through the writer, and the writer runs risk first.

**(b) Ports & adapters.** The engine core depends only on edge *interfaces* — `feed_source`,
`exchange_link`, `recovery_link`, `control_input`, `clock`. It does not know whether those are
in-process queues or sockets. Those three seams are exactly the three boxes in the EMSX
diagram: the **Market Data Handler**, the **Exchange Adapter**, the **Recovery Manager**. This
is what lets the same engine run two ways (next point) and what keeps the network out of the
logic.

**(c) Event sourcing with projections (a deliberate minimal subset).** The journal is an
append-only event store and the source of truth; the order book, positions, order states and
risk counters are *projections* folded from those events. A restart replays the log from a
snapshot to rebuild them. We deliberately did **not** build schema upcasting, a separate read
store, a CQRS command bus, or a projection framework — only the subset that delivers two
properties the case demands: "rebuild state from the log alone", and "explain why we sent this
order at this price".

**Two drivers, one engine.** Because of (b), the identical engine core runs in two harnesses:

| | **Driver 1 — `deterministic_sim`** | **Driver 2 — networked apps** |
|---|---|---|
| Feed | in-memory queue, deterministic | UDP multicast (lossy, gaps) |
| Orders + reports | direct calls | TCP 1 (persistent order session) |
| Recovery / query | in-process | TCP 2 (reliable query/retransmit) |
| Clock | logical `SimClock` | monotonic `RealClock` |
| Threads | single, synchronous | writer + edge ingress |
| Purpose | **correctness & every scored number** | **survives the real network** |

Driver 1 is built first and is **authoritative**: it is single-threaded and seeded, so every
correctness test and every latency figure is reproducible. Driver 2 is built second and proves
the same design survives UDP loss and TCP disconnects. The three connections — UDP market data,
TCP 1 for orders/reports, TCP 2 for query/recovery — match the EMSX architecture exactly.

## 5.1 Order lifecycle

Every order is an explicit object with an identity and a state machine. Nothing is implicit;
there are no holes where "we think we sent something".

```
PendingNew ──risk──► Rejected                                        (terminal, internal)
     └──approve──► Sent ──ack──► Working ──► PartiallyFilled ──► Filled   (terminal)
                    │                                    └──► Canceled     (terminal)
                    └── (restart: Sent, no terminal) ──► Unknown ──TCP 2 query──► resolve
```

The order is **created in the OMS *before* the risk check**, not after. That is a deliberate
choice: it means every intent — *including a reject* — is a durable, auditable object with an
id and a terminal state, so "why did we not trade that opportunity?" always has an answer
(`Rejected`, with the reason), instead of a silent gap. Rejects cost nothing on disk, because
the only durability barrier sits later, at the gateway (see 5.2).

Each state transition emits a journaled event. The state machine is total: there is no input
in any state that leaves an order undefined. The one genuinely hard state is `Unknown` — a
`Sent` order with no terminal event after a restart — and that is the subject of 5.2.

## 5.2 Exactly-once order submission

This is the heart of the safe path, and it is the payments-idempotency pattern applied to
orders — including where that pattern *breaks*.

**The guarantee.** An order the strategy decides to send reaches the exchange **exactly once**,
even across a process crash, a restart, or a mid-flight disconnect. Not at-least-once (which
double-trades) and not at-most-once (which silently drops a trade).

**Three mechanisms, together:**

1. **An idempotency key — the `ClOrdId`.** The OMS mints it deterministically: engine id in the
   high 16 bits, a monotonic counter in the low 48. It is reproducible after a restart and two
   engines can never collide. It is the stable name of the order everywhere — journal, wire,
   reconciliation.

2. **Write-ahead.** The `OrderSent` event is made durable **before** the order leaves the
   gateway. This is the write-ahead rule: if it is on the wire, it is on disk first. The
   durability barrier is the *only* `fsync` on the hot path, and it sits at the gateway — so
   rejects and internal transitions pay no disk latency, only real outbound orders do.

3. **Resolve by querying, never by resending.** On restart, an order in `Sent` with no terminal
   event is in the `Unknown` state. The naïve fix — resend it — is a bug: the order may already
   have traded, and a resend double-trades. Instead the Recovery Manager **queries the exchange
   over TCP 2** (an order-status request) and adopts the truth: if it traded, record the fill;
   if it never arrived, only *then* is it safe to send. This is precisely where the payments
   pattern transfers and precisely where a blind retry would break it.

**Why it is safe to be weaker about durability later (a forward link to Part C).** L1 and L2
keep "durable before send" against *power loss*. L3 relaxes it to "page-cache before send" —
which survives a process crash but could lose a few milliseconds of orders on a true power cut
— and closes that window with **order-level reconciliation**: on restart, any order the venue
reports as live but that is missing from our journal is re-adopted by `ClOrdId` (never resent).
The exactly-once guarantee is preserved; only the mechanism that backs it changes, consciously.

## 5.3 Pre-trade risk and the kill switch

**Risk is fail-closed and cannot be bypassed.** Because of the single-writer design, the only
path to the gateway is through the writer, and the writer runs the risk gate first. There is no
"fast path around risk". If risk cannot make a decision, the answer is **no** — it rejects, it
does not wave the order through.

The gate runs six checks on every leg before an order can leave `PendingNew`:

1. **Order-rate limit** — caps orders per interval (stops a runaway loop flooding the venue).
2. **Max order size** — per-order quantity ceiling.
3. **Position limit** — projected post-fill position stays within bounds. In-flight
   (sent-but-unfilled) orders are **reserved** against this limit, so an engine that races ahead
   of its fills (as the async L2/L3 paths can) cannot over-trade a limit the synchronous path
   respected.
4. **Max notional / exposure** — rupee exposure ceiling, fed by the portfolio manager.
5. **Price sanity (fat-finger)** — reject orders priced implausibly far from the book.
6. **Kill-switch state** — if the engine is halted, every order is rejected, full stop.

**The kill switch** is a single authoritative flag the writer checks last. Tripping it (by a
control command, or automatically on a breach) halts all new orders immediately and
deterministically — there is no window where an order slips out after the halt, because the
check and the send are on the same thread, in order. A halt is a first-class, tested state, not
an exception path.

## 5.4 Audit, time, and failover

**Audit — the journal is the truth.** Every state change is an event in the append-only
journal. Three things follow for free: a complete audit trail ("what did the engine know and do,
in order?"), the ability to answer "why this order at this price" by replaying to that point,
and **rebuild-from-the-log**: on restart the engine replays from a snapshot and reconstructs the
exact book, positions and order states. `make print_logs` decodes the journal into a
human-readable event log — the same bytes the engine trusts.

**Time.** Time is a *port* (`clock`), not a call to the OS. Driver 1 uses a logical `SimClock`
so runs are bit-reproducible and tests can advance time deliberately (e.g. to fire the
order-rate window or a timeout); Driver 2 uses a monotonic `RealClock`. Latency is always
measured with a monotonic source, never wall-clock, so an NTP step can never produce a negative
interval.

**Failover and recovery.** Three distinct failures, three distinct answers, each tested:
- **Process crash / restart:** replay the journal → exact state; resolve `Unknown` orders by TCP-2
  query (5.2). No double-trade, no lost trade.
- **UDP gap (dropped market-data packet):** the Market Data Handler detects the sequence gap and
  requests a retransmission over TCP 2; the book stays consistent. A gap is healed, not ignored.
- **End-of-day reconciliation:** our order/fill records are checked against the exchange's; any
  break is flagged (an order missing at the exchange, or one the exchange has that we do not).
  This is the backstop that catches anything the live path missed.

---

# Part B — The engine (what's in the repo, and why you can trust it)

The written deliverable covers A and C; this half-page is a map of the code (Part B) so the
repository is navigable and the correctness evidence is explicit.

**Run it (one command each):**

```
make            # configure + build (CMake + Ninja, release)
make test       # the full suite
make asan       # the suite under AddressSanitizer + UBSan
make sim        # Driver 1: full 1,000,000-message in-process day (authoritative)
make bench      # 5.5 tick-to-trade latency breakdown, by stage
make sweep      # 5.6 price-of-a-microsecond capture/profit curve
make net-demo   # Driver 2: exchange + EMSX over UDP + TCP 1 + TCP 2
make print_logs # decode the journal into a readable event log
```

**Module map (the "must-have" list, properly named):** `market_data_handler`, `order_book`,
`strategy_engine`, `order_manager` (OMS), `risk_manager`, `portfolio_manager`, `order_gateway`,
`kill_switch`, `recovery_manager`, `reconciliation`, wired by the `trading_engine` orchestrator;
`exchange_simulator` provides the matching engine, the seeded 1M-message stream (100k/s opening
burst → 20k/s steady, ≥1000 book depth, ≥1000 ground-truth arbitrages) and fault injection.

**Why you can trust it — correctness is demonstrated, not asserted.** Driver 1 is single-threaded
and seeded, so it is authoritative, and **33 tests** pin the hard properties down: exactly-once
across a crash mid-order; duplicate, out-of-order and missing execution reports; a UDP sequence
gap and its recovery; kill-switch timing (no order escapes a halt); a reconciliation break;
deterministic rebuild from the journal. All green in release **and** under ASan/UBSan. The
latency-optimised paths (L1/L2/L3) are opt-in and never disturb Driver 1's determinism, so every
scored number in Part C comes from the same engine the tests certify.

---

# Part C — The fast path (measure, then optimise)

## 5.5 Race your own engine

Full method and every round (including the dead ends) are in `docs/lab_notebook.md`; this is the
result and what it means. All figures are tick-to-trade on Driver 1 (in-process, single-thread,
seeded, full-speed replay of the 1M-message stream), **risk in the path for every round**, on an
Apple A18 Pro (6 cores, 2P+4E; 128-byte cache line). We report **p50/p99/p99.9/max by stage** and
ignore the mean on purpose: a trade is a race, so the *tail* — how often we arrive too late — is
what matters, and a single million-fast-ticks mean would hide a 24 ms stall entirely.

**Baseline (correctness-first, un-optimised), by stage, nanoseconds:**

| Stage | p50 | p99 | p99.9 | max |
|---|---|---|---|---|
| feed_decode | 42 | 84 | 209 | 61,709 |
| book_update | 417 | 3,625 | 7,417 | **10,701,167** |
| strategy | 42 | 125 | 375 | 92,750 |
| risk | 83 | 750 | 1,750 | 16,083 |
| journal_write | **3,912,125** | 4,979,750 | 10,212,417 | 16,450,458 |
| order_send | 3,208 | 18,208 | 60,417 | 3,867,375 |
| **tick_to_trade** | **7,656,167** | 9,786,208 | 15,945,042 | 24,428,375 |

**What dominates — and the whole story of the optimisation.** The synchronous per-order
disk-flush (`journal_write`, a `F_FULLFSYNC` to the platter) is **~99% of tick-to-trade**: ~3.9 ms
per leg, two legs, ≈ the 7.66 ms median. The actual decision logic — decode, book, strategy,
risk, send — is already sub-microsecond. The order book's `std::map`/`std::list` is the only other
wall, and only in the *tail*: a **10.7 ms max** stall from a tree rebalance/allocation during the
opening burst (invisible in the median, and the direct cause of the 09:15 incident in 5.8).

**Three rounds (hypothesis → change → measured):**

- **L1 — durability off the hot path.** Keep strict write-ahead and exactly-once, but batch both
  legs into one durability barrier, move the journal write to a **background group-commit thread**,
  and use `fsync` (durable to the OS/device) instead of `F_FULLFSYNC` (flush through to the
  platter). Result: **tick-to-trade 7.66 ms → ~40 µs, about 190×**. *Recorded dead end:*
  group-commit while *keeping* `F_FULLFSYNC` only reached ~3.7 ms — the flush **primitive**, not
  the batching, was the lever.
- **L2 — async output pipeline (LMAX-Disruptor style).** L1 proved the engine is now
  *durability-bound*: it blocks ~38 µs on the barrier before each send. L2 gets the fsync and the
  network **off the engine thread** entirely — one producer (engine) to two busy-spinning consumers
  (a group-commit journal thread, and a sender that transmits only after the durability watermark
  passes, so "durable before send" is correct by construction). The inbound report path becomes a
  lock-free SPSC ring too, so the whole engine is lock-free and allocation-free.
- **L3 — mmap journal + send-immediately.** The only way below the fsync floor is the one L1 named:
  relax durability. The journal append becomes a `memcpy` into a memory-mapped file (**~52 ns, no
  syscall**) and the order is sent immediately; device durability is batched on a background
  `msync` thread, and the power-loss window is closed by reconciliation (5.2).

**The numbers that matter across rounds** (engine occupancy = `tick_to_decision`; order-to-wire at
a sustainable pace; nanoseconds unless stated):

| | Baseline | L1 | L2 | L3 | L3-inline |
|---|---|---|---|---|---|
| Journal append (p50) | 3,992,042 | 42 | 42 | **41** | 41 |
| Engine occupancy / order (p50) | ~3.9 M | ~39,000 | 542 | 292 | **167** |
| Order-to-wire (p50) | 7.66 M | ~39,000 | ~75,000 | 333 | **167** |
| Throughput, flood (orders/s) | — | 48 k | 187 k | **3.5 M** | — |

**The honest conclusions** (defended in full in the notebook):
1. The engine is **durability-bound, not compute-bound**. The ~38 µs fsync dwarfs the ~300 ns of
   real compute. No book or compute micro-optimisation moves the p50 below the fsync.
2. **There is no free lunch, and we don't pretend otherwise.** L2's *median* order-to-wire is
   slightly *higher* than L1's (a cross-thread handoff on top of one fsync) — its win is ~6×
   throughput and a tail that survives bursts (140× better p99.9 under load), not single-order
   latency. L3's median collapses to sub-µs *only* because it relaxes durability, and it pays with
   a worse extreme tail under sustained overload and a weaker power-loss guarantee.
3. We kept all four modes in the tree, opt-in, because the right one depends on the need: L1/L2 for
   power-loss durability, L3 for lowest median where reconciliation covers the gap.

## 5.6 The price of a microsecond

*The brief: add a rival that sees the same ticks and reacts after a fixed delay; sweep our latency
from well ahead to well behind; chart capture and profit vs our latency relative to the rival;
explain the curve and the point where being faster stops paying; and say which strategies have this
winner-takes-most shape and where Brindco should and should not compete on speed.*

**How we built it — the rival contests the *same* opportunities.** The rival is not a toy that buys
blindly; it reuses the **real `StrategyEngine`**, so it sees the identical ticks, finds the identical
arbitrages, and competes for the identical fills — the only difference is a configurable reaction
delay. We then measure capture two ways, which agree: an **analytical sweep** (`make sweep` →
`rival_sweep`) that models the race with liquidity decay over an opportunity's lifetime, and a
**live validation** (`rival_live`) that injects both participants into the **real matching engine**
and lets its FIFO priority and fair-value requote decide every winner. The browser demo
(`hft_rival_simple.html`) renders the same curve interactively from the measured L1/L2/L3
percentiles.

**Crucially, the sweep is anchored on our *real* measured speed.** We do not assume we start at zero
latency. Row zero of the sweep is our actual engine — ~0.3 µs — and the brief's "add artificial
delay" is applied *from there*. So the x-axis reads directly as: *how much slower could we afford to
be?*

**The curve, and where speed stops paying.** Plotting capture against our latency relative to the
rival produces an **S-curve** with three regions:

- **Far left (we are ahead, Δ < 0):** capture ≈ 100%. We beat the rival to every fill. Here an extra
  microsecond of *our* speed buys **nothing** — the opportunities are already ours.
- **The knee (Δ ≈ 0, a dead heat):** capture swings from ~100% to ~0% across a *microsecond-wide*
  band. The derivative is enormous. **This, and only this, is where a microsecond is worth money.**
- **Far right (we are behind, Δ > 0):** capture ≈ 0% (or a residual floor). We are too late; buying
  more speed from far back is throwing money at a race we've already lost for these opportunities.

**Winner-takes-all vs winner-takes-most.** The *shape* depends on what the loser gets. When the first
order takes the whole opportunity (thin liquidity, a single marketable level), the curve is a near
**step** at Δ = 0 — pure winner-takes-all. When there is enough size for the slower party to get a
partial fill (deeper book), the right side of the knee **declines gradually** (100% → ~50% → ~25% →
0%) rather than cliff-edging — winner-takes-**most**. Our live run shows both: a sharp step for a
single-level opportunity, and a graded 100→50→25→0 decline when the rival only takes a share.

**The verdict for Brindco — and it is the point of the whole exercise.** Two facts decide it:

1. *We are already far left of the knee.* At our measured ~0.3 µs against a plausible 50 µs rival we
   capture **100%**, with **~49 µs of headroom** — we could *add* ~49 µs of delay before we even
   reach the dead heat. Our engine is not the bottleneck.
2. *The knee is only steep for microsecond-lived opportunities.* The whole curve's steep region is
   microseconds wide. Whether that matters depends entirely on **how long an opportunity lives** —
   the window. For a true HFT strategy the window is microseconds and the knee is the business. For
   a strategy whose edge persists for **minutes**, the knee is irrelevant: by the time it closes,
   latency differences of microseconds are rounding error.

Brindco's desk trades **daily to intraday**. Its opportunities live for minutes, not microseconds.
Therefore **Brindco should *not* compete on speed for its core book** — it would be buying the steep
part of a curve its strategies never touch. The money is in correctness, cost, capacity and signal
quality, every one of which our safe-path work serves. Speed is worth buying **only** if Brindco
deliberately runs a latency-sensitive sleeve (an arb like this one), and even then this study prices
the budget exactly: *get inside the rival's reaction time, then stop* — further microseconds past the
knee capture nothing more.

## 5.7 Where to draw the line in silicon

*Separating real latency engineering from folklore — and saying which, if any, Brindco should buy.*

Our measured software numbers are the anchor: the engine **decides in ~167–292 ns** and a journal
append is **~52 ns**. The interesting question is therefore not "can hardware make the compute
faster?" (it is already negligible) but "what does each rung of the hardware ladder *actually* remove
from the real latency, and at what cost?"

| Approach | Typical tick→trade | What it genuinely buys | Cost & complexity | Verdict for Brindco |
|---|---|---|---|---|
| **Tuned C++ on a stock server** *(what we built)* | ~0.2–0.4 µs compute; µs-scale to the wire through the kernel | A correct, measurable, maintainable engine; the compute is already a non-issue | Low — ordinary hardware, one codebase | **This is the right level.** The work that pays is on disk and the network, not the CPU. |
| **Kernel-bypass networking** (DPDK, Solarflare Onload, io_uring) | Shaves single-digit µs off send/receive by skipping the kernel stack | Real, repeatable µs on the wire path | Moderate — a NIC and a more fragile deployment | **Only for a latency sleeve.** Buys µs that Brindco's minute-lived edges don't need. |
| **Colocation at the exchange** | Removes hundreds of µs–ms of *geographic* distance to NSE | The single biggest real latency lever, and it needs no silicon | Recurring rack/line fees | **The only "fast" spend worth considering**, and still only for a sleeve. |
| **FPGA NIC** (feed decode / simple order logic in gates) | Deterministic ~50–100 ns tick→trade for *fixed, simple* logic | Real but **narrow**: great for a quote/cancel or a one-line arb; hostile to branchy logic + a six-check risk gate | High — HDL skills, re-synthesis on every logic change, hard to test | **Folklore for this book.** Our strategy+risk doesn't fit gates cleanly, and the win is ns we don't need. |
| **Full ASIC** | ~tens of ns | The last few ns, fixed in silicon forever | Very high — only economic at HFT-firm scale | **Folklore.** Not remotely justified for a family office. |

**The line, stated plainly.** For Brindco's strategies the real latency is dominated by two things
that **no silicon removes**: the **durability floor** (the fsync — tens of µs — which is a storage
and durability-policy choice, exactly the L1→L3 trade we measured) and the **distance to the
exchange** (which colocation, not a chip, addresses). Custom silicon (FPGA/ASIC) buys *nanoseconds of
compute* that our software already delivers, at a large cost in skills, testing and agility. The
honest, measurement-earned recommendation: **buy none of it for the core book.** If and only if
Brindco runs a dedicated latency-sensitive sleeve, the sensible ladder is colocation first, then
kernel-bypass — and stop there. FPGA/ASIC is a solution to a problem Brindco does not have.

## 5.8 The 09:15 incident

*At the Monday open the desk reports the engine "froze" for a few seconds. The metrics around 09:15:*

| Metric | Normal | At 09:15 |
|---|---|---|
| Allocations/s | 0 | **31,000** |
| Log lines/s | 2,000 | **96,000** |
| Inbound queue wait | 3 µs | **350 ms** |
| Order-book depth | 400 | **3,000** |
| Order-book apply p99.9 | 4 µs | **610 µs** |
| Packets dropped | 0 | **0** |
| Sequence gaps | 0 | **0** |

**Diagnosis — it is not the network, it is us.** The two most tempting culprits are ruled out by the
data: **packets dropped = 0 and gaps = 0** mean the feed arrived *whole and in order*. This is not a
market-data problem. It is the engine's own processing thread falling behind the opening burst, and
the metrics show the exact chain:

1. The open is the 100k/s burst (the same one in the 5.5 data). Book depth jumps **7.5×**
   (400 → 3,000).
2. In the baseline `std::map`/`std::list` book, a deeper book means **allocation** (tree/list nodes:
   0 → 31k/s) and more pointer-chasing, pushing **order-book apply p99.9 from 4 µs to 610 µs** — the
   same `std::map` burst-stall that produced the 10.7 ms max in 5.5.
3. Simultaneously, **synchronous logging explodes** (2k → 96k lines/s). Each line is a
   format-and-write *on the hot thread*. At 96k/s that is a second self-inflicted stall stacked on
   the first.
4. The processing thread can no longer keep up with the inbound rate, so the **queue wait balloons to
   350 ms**. *That 350 ms is the "freeze"* — orders are being decided on a third-of-a-second-stale
   book, or not at all, exactly when the open is most volatile.

So: a **self-inflicted compute/IO stall under burst — allocation and synchronous logging on the hot
path — not a network fault.** It is precisely the failure mode our 5.5 baseline exhibited.

**The fix — and most of it is already built.** This incident is the business case for L1 and L2:
- **Get allocation off the hot path:** preallocated, allocation-free structures sized for the *open*
  (depth 3,000), not the average (400). *(L2: allocation-free; reserved once.)*
- **Get logging off the hot path:** never format-and-write on the engine thread; hand log records to
  an async ring and format them elsewhere, sampled under load. *(L2: the async output pipeline is
  exactly this discipline.)*
- **Get durability off the hot path:** the background group-commit journal, so a flush never stalls
  decisions. *(L1.)*
- **Add backpressure / load-shedding:** when inbound queue wait exceeds a budget, the engine should
  **trip the kill switch or drop to quoting-only** rather than trade on stale data — a safe-path
  response to a fast-path failure, tying 5.8 back to 5.3.

The lesson that ties Part C together: the engine's worst enemy at the open was never the rival or the
network — it was its own hot path doing work (allocating, logging, flushing) that belongs somewhere
else. Measuring first (5.5) is what turned a vague "it froze" into a one-line root cause and a fix we
had already largely shipped.

---

## Closing: decisions, shortcuts, and what we'd change

**Decisions we'd defend.** Single-writer for state (determinism + unbypassable risk) is the decision
everything else rests on. Build Driver 1 first and make it authoritative, so every number and every
correctness claim is reproducible. Create orders before risk-checking them, so rejects are auditable.
Resolve `Unknown` orders by querying, never resending. Keep every optimisation opt-in so the certified
engine is never disturbed. Measure before optimising — it is what made L1's 190× obvious and kept us
from polishing a compute path that was never the bottleneck.

**Shortcuts taken (deliberate, and stated so the review can probe them).** The FIX logon/ResendRequest
*wire protocol* is modelled at the port boundary, not implemented — there is no FIX stack; this project
uses a framed binary protocol over TCP. The L3 durability relaxation (page-cache before send) is weaker
than L1/L2 and leans on reconciliation to close the power-loss window — chosen consciously, not by
accident. Latency figures are from an Apple A18 Pro with **heterogeneous P/E cores and advisory-only
thread affinity**, so the tails are noisier than a pinned Linux box would give; the numbers are for
*relative* comparison across rounds, exactly as the brief intends.

**What we'd do with more time.** Pin the engine to a P-core and prefault the mmap to tighten the L3
inline tail; add a snapshot/compaction cadence to bound journal replay time; build the `terminal_view`
blotter (order entry + kill switch) and replay a real NSE sample; and, if a latency sleeve is ever
greenlit, prototype the colocation + kernel-bypass path that 5.7 identifies as the only "fast" spend
worth making.
