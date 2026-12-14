# benchmarks/ — cross-cutting latency work (5.5) and the price-of-a-microsecond sweep (5.6).
add_executable(latency_bench latency_bench.cpp)
target_link_libraries(latency_bench PRIVATE
  brindco::deterministic_sim
  brindco::telemetry
  brindco_flags)
