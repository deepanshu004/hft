# Brindco EMSX — Architecture

> One engine, made to earn trust twice: first **safe** (correct under failure), then
> **fast** (tick-to-trade measured and optimised). This document is the design of record;
> it feeds the Part A design note.

## 1. Three load-bearing ideas

Everything else follows from these.

**(a) Hybrid single writer.** One thread owns *all* mutable state (order book, OMS,
positions, risk counters) and is the *only* mutator. Every input — market data, execution
reports, timers, control commands — is serialized into one inbound queue and drained one
event at a time. I/O (network ingress, journal flush) runs on separate edge threads that
hand off via lock-free SPSC queues. "Hybrid" = single-writer for *state*, multi-threaded
for *I/O*. In `deterministic_sim` it collapses to a single thread (no ingress threads) so
runs are bit-reproducible.

Consequences: determinism, no locks on the hot path (predictable tails), and **risk that
cannot be bypassed** — nothing reaches the gateway except through the writer, which always
runs risk first.

**(b) Ports & adapters.** The engine core depends only on edge interfaces — `feed_source`,
`exchange_link`, `recovery_link`, `control_input`, `clock`. It never knows whether those
are in-process queues or sockets. These three seams are the three boxes in the EMSX
diagram: Market Data Handler, Exchange Adapter, Recovery Manager.

**(c) Event sourcing with projections (minimal subset).** The journal is the append-only
event store and the source of truth. The order book, positions, order state and risk
counters are *projections* folded from events; a restart replays the log (from a periodic
snapshot) to rebuild them. We deliberately do **not** build: schema versioning/upcasting, a
separate read store, a CQRS command bus, or a projection framework. That minimal subset is
what delivers "rebuild from the log alone" and "why did we send this order at this price".

## 2. Repository layout

```
shared/              CONTRACT layer — types, time, protocol, codec, instruments
                       Rule: apps -> shared (yes); app -> app (NEVER). No business logic.
exchange_simulator/  APP 1 "Exchange": matching, seeded stream, ground truth, fault injection
trading_system/      APP 2 "EMSX": engine core (lib) + networked app
trading_bot/         APP 3: the rival participant (5.6)
deterministic_sim/   DRIVER 1: in-process, single-thread, seeded — AUTHORITATIVE
benchmarks/          5.5 latency harness, 5.6 latency sweep
tests/               cross-app scenario tests
telemetry/ journal/  cross-cutting: latency histograms, append-only event store
```

Each app is **`lib/` + thin `app/`**. The engine core is a library so that `deterministic_sim`
(Driver 1) and `trading_system/app` (Driver 2) run the *identical* code — otherwise Driver 1
could not be authoritative.

## 3. The two drivers

| | Driver 1 — `deterministic_sim` | Driver 2 — networked apps |
|---|---|---|
| Feed | in-memory queue, deterministic | UDP multicast (lossy, gaps) |
| Orders + reports | direct calls | TCP 1 (persistent) |
| Recovery / query | in-process snapshot | TCP 2 (reliable) |
| Clock | `SimClock` (logical) | `RealClock` (monotonic) |
| Threads | single, synchronous | writer + edge ingress |
| Purpose | correctness, exactly-once, every scored number | survives the real network |

Build Driver 1 first; it is authoritative. Build Driver 2 second; it proves the design
survives the network.

## 4. Pipeline

```
HOT PATH  (tick -> trade)
  Exchange ─UDP→ market_data_handler (decode · seq-gap) → order_book → strategy_engine
           → order_manager (create · mint ClOrdId · PendingNew) → risk_manager (checks)
           → kill_switch → order_gateway (fsync OrderSent · exactly-once) ─TCP1→ Exchange

RETURN PATH   Exchange ─TCP1→ exchange_adapter → order_manager (match ClOrdId) → portfolio_manager
RECOVERY      recovery_manager ⇄ TCP2 ⇄ Query/Snapshot Server
```

All of `market_data_handler … order_gateway` runs in the one single-writer thread; every
state change emits a journaled event. **Order is created in the OMS before risk checks** so
every intent — including rejects — is an auditable object with an id and a terminal state;
the only durable `fsync` stays at the gateway, so rejected orders pay no disk latency.

## 5. Order lifecycle & exactly-once

```
PendingNew ─risk─► Rejected                                    (terminal, internal)
     └─approve─► Sent ─ack─► Working ─► PartiallyFilled ─► Filled   (terminal)
                   │                                 └─► Canceled    (terminal)
                   └─ (restart: Sent, no terminal) ─► Unknown ─TCP2 query─► resolve
```

The idempotency key is the `ClOrdId`, minted monotonically by the OMS and journaled. The
write-ahead rule: `OrderSent` is fsynced *before* the order leaves the gateway. On restart,
a `Sent` with no terminal event is resolved by **querying TCP 2 — never a blind resend**
(a duplicate order has already traded). This is exactly where the payments idempotency
pattern transfers, and exactly where it breaks.

## 6. Target machine (for Part C honesty)

Apple A18 Pro, arm64, 6 cores (2 performance + 4 efficiency), 8 GB RAM, **128-byte cache
line**, 16 KB pages, L1d 64 KB / L2 4 MB, macOS 26. Apple clang 21, C++20.

Implications carried into Part C: heterogeneous P/E cores inflate tail latency (pin to P
cores); macOS thread affinity is advisory on Apple Silicon (true pinning/isolation is a
Linux/colocation capability — a 5.7 point, not a 5.5 one); alignment/false-sharing work
must target **128 bytes**, not the 64 bytes most HFT literature assumes.
