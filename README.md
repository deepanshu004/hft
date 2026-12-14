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

Phase 0 (foundations) — workspace, shared types, clock, telemetry, journal skeleton, tests.
See `docs/PLAN.md` for the phase roadmap and `docs/ARCHITECTURE.md` for the design.
