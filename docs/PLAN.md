# Brindco EMSX — Phase Plan

Baseline first (correctness), then optimise (speed). `deterministic_sim` (Driver 1) is the
authoritative gate before any networked or performance work. The **Baseline tag** is locked
before optimisation begins.

| Phase | What we build | Exit gate | Brief § |
|---|---|---|---|
| **0 · Foundations** ✅ | CMake workspace · `shared/types` · `shared/time` (Clock port) · `shared/protocol`+`codec` · `shared/instruments` · `telemetry` histogram · `journal` (append-only + replay) · test harness | Builds + tests from one command (also under ASan/UBSan) | infra, §5.4, §7 |
| **1 · Exchange simulator (lib)** | matching engine · resting book · seeded stream generator (1M msgs, 100k/s burst→20k/s steady, 45/30/20/5 mix, ≥1000 depth, ≥1000 ground-truth arbs) · fault injection | Identical stream from fixed seed; spec asserted in tests | B-1, data spec |
| **2 · Trading system core (lib)** | event model + projections · `market_data_handler` · `order_book` · `strategy_engine` · `order_manager` (OMS) · `risk_manager` · `portfolio_manager` · `order_gateway` · `kill_switch` · `recovery_manager` · `reconciliation` · `trading_engine` · `ports` · `adapters/inprocess` | Engine assembles; per-module unit tests green | B-3/4/5, §5.1/5.2/5.3 |
| **3 · Driver 1 — `deterministic_sim`** ★ | in-process wiring · single-thread · SimClock · seeded | Cross-app correctness suite green (exactly-once under crash/retry/restart, out-of-order/dup/missing reports, seq-gap recovery, kill-switch timing, reconciliation break, rebuild-from-journal) → **AUTHORITATIVE** | B-2/6/7/8/10, §5.1/5.2/5.4 |
| **4 · Driver 2 — networked (3 conns)** | `adapters/networked` (UDP · TCP1 `exchange_adapter` · TCP2 recovery) · the 3 apps · `run_net_demo.sh` | Survives disconnect mid-order → resume + resync (no dup/lost) via query, not resend | §5.2, §5.4, the diagram |
| **═══ BASELINE TAG ═══** | freeze; capture 5.5 baseline by stage | Baseline latency report archived | — |
| **5 · Part C measure & analyze** | `benchmarks/` 5.5 harness (per-stage p50/p99/p99.9/max) · 5.6 rival sweep (capture/profit curve) · write 5.7 + 5.8 | Numbers reproduce from one command; curve plotted | 5.5/5.6/5.7/5.8 |
| **6 · Optimize L1→L2→L3** | L1 no hot-path alloc + journal off hot path · L2 flat-array/SoA book, de-virtualised dispatch, SPSC rings · L3 busy-poll, 128-byte alignment, batching, TSC, P-core affinity where macOS allows | Each round measured (incl. failures); full correctness suite re-run; risk still in path | 5.5 (≥3 rounds) |
| **7 · Write-up** | design note (A, 3–4pp) · fast-path doc (C, 5–6pp) · lab notebook · combined 9–11pp + ½-page summary | Matches §7 format | A, C, §7 |
| **8 · Stretch (cut first)** | `terminal_view` (blotter · order entry · kill switch) · real NSE sample replay | Only if time remains | stretch |

## Component → phase

| Thing | Built in |
|---|---|
| shared types / time / telemetry · journal | **P0** ✅ |
| exchange_simulator (matching + generator + faults) | **P1** |
| trading_engine · market_data_handler · order_book · strategy_engine · order_manager · risk_manager · portfolio_manager · order_gateway · kill_switch · recovery_manager · reconciliation | **P2** |
| network adapters (UDP / TCP1 / TCP2) | **P4** |
| deterministic_sim (Driver 1) | **P3** |
| networked apps (Driver 2) | **P4** |
| 5.5 / 5.6 benchmarks | **P5** |
| L1 / L2 / L3 optimizations | **P6** |
| design note · fast-path doc · README | **P7** |
| terminal_view · real NSE replay | **P8** |

## Effort mapping to the brief

P1–P4 = **Part B (40%)** + the decisions feeding **Part A**; P5–P6 = **Part C (40%)**;
P7 writes up **A (20%) + C**. Everything before the Baseline tag is correctness; everything
after is speed — the "earn trust twice" split.
