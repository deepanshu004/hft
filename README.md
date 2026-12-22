# Brindco EMSX

An in-house execution management system and trading engine, built for the Brindco MTS
case. One engine, made to earn trust twice: first **safe** (correct under failure), then
**fast** (tick-to-trade measured and optimised).

- **Language:** C++20
- **Build:** CMake + Ninja (monorepo / modular monolith)
- **Concurrency:** hybrid single-writer — one thread owns all state; I/O lives at the edges
- **Two run modes:** `deterministic_sim` (Driver 1, authoritative) and the three networked
  apps over UDP + TCP (Driver 2), sharing the identical engine core.

## Build & test

```sh
brew install cmake ninja      # one-time
make                          # configure + build (release)
make test                     # run the test suite
make asan                     # build + test under AddressSanitizer + UBSan
make sim                      # Driver 1: full 1M-message in-process run (authoritative)
make bench                    # 5.5 tick-to-trade latency breakdown, by stage
make pipeline-bench           # 5.5 L1/L2/L3 output-path comparison
make sweep                    # 5.6 price-of-a-microsecond capture/profit curve
make net-demo                 # Driver 2: exchange + EMSX over UDP + TCP 1 + TCP 2
make print_logs               # decode the journal into a readable event log
```

Everything runs from one command and needs no paid services or special hardware.

## Repository layout

```
shared/              contract layer: types, time, protocol, codec, instruments  (apps -> shared only)
exchange_simulator/  APP 1 — the "Exchange": matching, seeded stream, fault injection
trading_system/      APP 2 — the "EMSX": the engine core (lib) + networked app
deterministic_sim/   DRIVER 1 — in-process, single-thread, seeded, authoritative
benchmarks/          5.5 latency harness (latency_bench, pipeline_bench), 5.6 rival sweep
pipeline/            L2/L3 lock-free output path (SPSC + multicast rings, Disruptor-style)
journal/             append-only event store: FileJournal, AsyncJournal (L1), MmapJournal (L3)
tests/               cross-app scenario tests
telemetry/           latency histograms, per-stage timers
docs/                SUBMISSION.md (the write-up), ARCHITECTURE.md, PLAN.md, lab_notebook.md
```

The 5.6 rival is **not a separate app** — it reuses the real `StrategyEngine`, so it contests the
same opportunities. It lives in `benchmarks/rival_sweep.cpp` (analytical capture/profit sweep) and
`benchmarks/rival_live.cpp` (validation through the real matching engine), with an interactive
browser demo in `hft_rival_simple.html`.

## Status — complete

**Safe path (Part B).** The full engine core, proven correct under failure by **33 tests**
(exactly-once across a crash, out-of-order/duplicate/missing reports, UDP gap recovery, kill
switch, reconciliation break, deterministic replay) — all green in release and under ASan/UBSan.
**Driver 1 is authoritative**; Driver 2 (UDP + TCP 1 + TCP 2) runs as two processes and recovers a
UDP gap via retransmission. Baseline tagged (`git tag baseline`).

**Fast path (Part C).** Tick-to-trade measured on Driver 1 and optimised across three rounds, dead
ends kept: baseline **7.66 ms** → L1 **~40 µs** (durability off the hot path, ~190×) → L2 async
output pipeline → L3 mmap + send-immediately (engine occupancy **167–292 ns**). The 5.6 rival sweep
and the 5.7/5.8 analyses are written up. L1/L2/L3 are opt-in and never disturb Driver 1 determinism.

## Documents

- **`docs/SUBMISSION.md`** — the write-up: ½-page summary + Part A (safe path, 5.1–5.4) + Part C
  (fast path, 5.5–5.8). The primary deliverable.
- **`docs/lab_notebook.md`** — the full 5.5 experiment log, every round with hypothesis → change →
  measured result, including the dead ends.
- **`docs/ARCHITECTURE.md`** — the design of record. **`docs/PLAN.md`** — the phase plan.
# hft
