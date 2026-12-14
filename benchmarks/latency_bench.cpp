// 5.5 - tick-to-trade latency on Driver 1 (full-speed, 1M messages, risk in the path).
// Runs two durability modes back to back on the same machine:
//   sync : FileJournal, F_FULLFSYNC (flush to platter) -- correctness-first baseline
//   L1   : AsyncJournal, group commit + background fsync -- durable-before-send, batched
// Reproduces from one command (make bench).
#include <cstdio>

#include <deterministic_sim/harness.hpp>
#include <telemetry/stage_timers.hpp>

using namespace brindco;

namespace {
double ms(std::uint64_t ns) { return static_cast<double>(ns) / 1e6; }

void row(const char* name, Histogram& h) {
  std::printf("  %-14s  n=%-9zu  p50=%9llu  p99=%10llu  p99.9=%10llu  max=%12llu\n", name,
              h.count(), static_cast<unsigned long long>(h.p50()),
              static_cast<unsigned long long>(h.p99()),
              static_cast<unsigned long long>(h.p999()),
              static_cast<unsigned long long>(h.max()));
}

StageTimers run(bool async, const char* journal_path, driver::RunResult& out) {
  driver::HarnessConfig cfg;
  cfg.measure_latency = true;
  cfg.async_journal = async;
  cfg.journal_path = journal_path;
  std::remove(journal_path);
  driver::Harness h(cfg);
  out = h.run();
  StageTimers t = std::move(h.engine().stage_timers());
  std::remove(journal_path);
  return t;
}
}  // namespace

int main() {
  driver::RunResult rs{};
  driver::RunResult ra{};
  StageTimers ts = run(/*async=*/false, "lat_sync.journal", rs);
  StageTimers ta = run(/*async=*/true, "lat_async.journal", ra);

  std::printf("=== 5.5 / L1 tick-to-trade latency (Driver 1, 1M messages) ===\n");
  std::printf("recorded Round 0 baseline (per-leg F_FULLFSYNC): tick_to_trade p50 = 7.66 ms\n");
  std::printf("messages=%zu  opportunities=%zu  orders_sent=%zu\n\n", ra.messages, ra.opportunities,
              ra.orders_sent);

  std::printf("                         sync (F_FULLFSYNC)      L1 (group-commit fsync)\n");
  std::printf("  durability barrier     p50 = %8.3f ms        p50 = %8.3f ms\n",
              ms(ts.journal_write.p50()), ms(ta.journal_write.p50()));
  std::printf("  tick_to_trade          p50 = %8.3f ms        p50 = %8.3f ms\n",
              ms(ts.tick_to_trade.p50()), ms(ta.tick_to_trade.p50()));
  std::printf("  tick_to_trade          p99.9=%8.3f ms        p99.9=%8.3f ms\n\n",
              ms(ts.tick_to_trade.p999()), ms(ta.tick_to_trade.p999()));

  std::printf("--- L1 per-stage (nanoseconds) ---\n");
  row("feed_decode", ta.feed_decode);
  row("book_update", ta.book_update);
  row("strategy", ta.strategy);
  row("risk", ta.risk);
  row("journal_write", ta.journal_write);
  row("order_send", ta.order_send);
  std::printf("  %s\n", "----------------------------------------------------------------------");
  row("tick_to_trade", ta.tick_to_trade);

  const std::uint64_t compute = ta.feed_decode.p50() + ta.book_update.p50() + ta.strategy.p50() +
                                ta.risk.p50() + ta.order_send.p50();
  std::printf("\ncompute path p50 (decode+book+strategy+risk+send, excl. durability) = %llu ns\n",
              static_cast<unsigned long long>(compute));
  std::printf("-> this is the floor L2/L3 attack; tick-to-trade above it is the durability cost.\n");
  return 0;
}
