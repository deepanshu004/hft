# benchmarks/ — cross-cutting latency work (5.5) and the price-of-a-microsecond sweep (5.6).
add_executable(latency_bench latency_bench.cpp)
target_link_libraries(latency_bench PRIVATE
  brindco::deterministic_sim
  brindco::telemetry
  brindco_flags)

# L2 — async output pipeline (Disruptor) vs L1 synchronous barrier, on an identical workload.
add_executable(pipeline_bench pipeline_bench.cpp)
target_link_libraries(pipeline_bench PRIVATE
  brindco::trading_system
  brindco::journal
  brindco::telemetry
  brindco::pipeline
  Threads::Threads
  brindco_flags)

# 5.6 — the price of a microsecond: a rival contests the same opportunities after a fixed delay.
add_executable(rival_sweep rival_sweep.cpp)
target_link_libraries(rival_sweep PRIVATE
  brindco::exchange_simulator
  brindco::trading_system
  brindco_flags)

# 5.6 live validation — the same race resolved by the real exchange's FIFO matching.
add_executable(rival_live rival_live.cpp)
target_link_libraries(rival_live PRIVATE
  brindco::exchange_simulator
  brindco::trading_system
  brindco_flags)
