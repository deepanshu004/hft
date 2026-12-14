// 5.5 - Race your own engine. Replays the full standard stream through Driver 1 at full speed
// with per-stage timing on, and prints the tick-to-trade latency breakdown (p50/p99/p99.9/max).
// Reproduces from one command; runs on the same machine each time.
#include <cstdio>

#include <deterministic_sim/harness.hpp>
#include <telemetry/stage_timers.hpp>

using namespace brindco;

namespace {
void row(const char* name, Histogram& h) {
  std::printf("  %-14s  n=%-9zu  p50=%8llu  p99=%9llu  p99.9=%9llu  max=%11llu\n", name, h.count(),
              static_cast<unsigned long long>(h.p50()), static_cast<unsigned long long>(h.p99()),
              static_cast<unsigned long long>(h.p999()), static_cast<unsigned long long>(h.max()));
}
}  // namespace

int main() {
  driver::HarnessConfig cfg;
  cfg.measure_latency = true;
  cfg.journal_path = "latency_bench.journal";
  std::remove(cfg.journal_path.c_str());

  driver::Harness h(cfg);
  const driver::RunResult r = h.run();
  StageTimers& t = h.engine().stage_timers();

  std::printf("=== 5.5 Baseline tick-to-trade latency (Driver 1, full-speed) ===\n");
  std::printf("messages=%zu  opportunities=%zu  orders_sent=%zu\n", r.messages, r.opportunities,
              r.orders_sent);
  std::printf("all figures in nanoseconds\n\n");
  row("feed_decode", t.feed_decode);
  row("book_update", t.book_update);
  row("strategy", t.strategy);
  row("risk", t.risk);
  row("journal_write", t.journal_write);
  row("order_send", t.order_send);
  std::printf("  %s\n", "----------------------------------------------------------------------");
  row("tick_to_trade", t.tick_to_trade);

  std::remove(cfg.journal_path.c_str());
  return 0;
}
