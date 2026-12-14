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
make bench                    # 5.5 tick-to-trade latency breakdown
make net-demo                 # Driver 2: exchange + EMSX over UDP + TCP 1 + TCP 2
```

Everything runs from one command and needs no paid services or special hardware.

## Repository layout

```
shared/              contract layer: types, time, protocol, codec, instruments  (apps -> shared only)
exchange_simulator/  APP 1 — the "Exchange": matching, seeded stream, fault injection
trading_system/      APP 2 — the "EMSX": the engine core (lib) + networked app
trading_bot/         APP 3 — the rival participant (5.6)
deterministic_sim/   DRIVER 1 — in-process, single-thread, seeded, authoritative
benchmarks/          5.5 latency harness, 5.6 latency sweep
tests/               cross-app scenario tests
telemetry/  journal/ cross-cutting: latency histograms, append-only event store
docs/                ARCHITECTURE.md, the phase plan, the written deliverables
```

## Status

Safe path (Part B) complete and **Driver 1 is authoritative**: the full engine core, proven
correct under failure by 25 tests (exactly-once across a crash, gap recovery, kill switch,
reconciliation break, deterministic replay), all green under ASan/UBSan. Baseline tagged
(`git tag baseline`) and the 5.5 tick-to-trade latency measured (see `docs/lab_notebook.md`).
Driver 2 (UDP + TCP 1 + TCP 2) runs as two processes and recovers a UDP gap via retransmission.

Next: optimization levels L1/L2/L3. See `docs/PLAN.md` for the roadmap and
`docs/ARCHITECTURE.md` for the design.
