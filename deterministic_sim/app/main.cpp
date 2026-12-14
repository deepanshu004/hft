// Driver 1 — the authoritative in-process run. Replays the full standard stream through the
// engine against the in-process exchange and prints a summary. One command, seeded, reproducible.
#include <cstdio>
#include <cstdlib>

#include <deterministic_sim/harness.hpp>

using namespace brindco;

int main(int argc, char** argv) {
  driver::HarnessConfig cfg;
  cfg.journal_path = "deterministic_sim.journal";
  if (argc > 1) cfg.feed_drop_prob = std::atof(argv[1]);  // optional feed packet-loss probability

  driver::Harness h(cfg);
  const driver::RunResult r = h.run();

  const auto stock_pos = h.engine().portfolio().position(cfg.engine.stock);
  const auto future_pos = h.engine().portfolio().position(cfg.engine.future);
  const bool stock_consistent =
      h.engine().book(cfg.engine.stock).best_bid() == h.reference_stock_book().best_bid() &&
      h.engine().book(cfg.engine.stock).live_orders() == h.reference_stock_book().live_orders();

  std::printf("Driver 1 (deterministic_sim)\n");
  std::printf("  messages            : %zu\n", r.messages);
  std::printf("  ground-truth opps   : %zu\n", r.opportunities);
  std::printf("  orders sent         : %zu\n", r.orders_sent);
  std::printf("  feed drops / retx   : %zu / %zu\n", r.feed_drops, r.retransmitted);
  std::printf("  final position      : stock=%lld  future=%lld\n",
              static_cast<long long>(stock_pos.value), static_cast<long long>(future_pos.value));
  std::printf("  engine book == ref  : %s\n", stock_consistent ? "yes" : "NO");

  std::remove(cfg.journal_path.c_str());
  return stock_consistent ? 0 : 1;
}
