// Driver 1 end-to-end: the full stream replays through the engine against the exchange;
// the engine captures arbitrage, stays book-consistent (even with feed packet loss, via
// retransmission), and the run is deterministic.
#include <cstdio>

#include <deterministic_sim/harness.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;

namespace {
driver::HarnessConfig small_cfg(const char* journal) {
  driver::HarnessConfig c;
  c.stream.total_messages = 100'000;
  c.stream.burst_messages = 50'000;
  c.journal_path = journal;
  return c;
}
}  // namespace

int main() {
  // --- clean run: captures arbs, book matches the pure-market-data reference ---
  {
    auto c = small_cfg("full_run_clean.journal");
    std::remove(c.journal_path.c_str());
    driver::Harness h(c);
    const auto r = h.run();
    CHECK(r.messages == 100'000);
    CHECK(r.opportunities >= 100);
    CHECK(r.orders_sent > 0);
    CHECK(r.feed_drops == 0);
    CHECK(h.engine().book(c.engine.stock).best_bid() == h.reference_stock_book().best_bid());
    CHECK(h.engine().book(c.engine.stock).best_ask() == h.reference_stock_book().best_ask());
    CHECK(h.engine().book(c.engine.stock).live_orders() == h.reference_stock_book().live_orders());
    CHECK(h.engine().book(c.engine.stock).verify());
    std::remove(c.journal_path.c_str());
  }

  // --- faulted feed: drops -> gaps -> recovery; the book is still consistent ---
  {
    auto c = small_cfg("full_run_faulted.journal");
    c.feed_drop_prob = 0.05;
    std::remove(c.journal_path.c_str());
    driver::Harness h(c);
    const auto r = h.run();
    CHECK(r.feed_drops > 0);
    CHECK(r.retransmitted > 0);
    CHECK(h.engine().book(c.engine.stock).live_orders() == h.reference_stock_book().live_orders());
    CHECK(h.engine().book(c.engine.stock).best_bid() == h.reference_stock_book().best_bid());
    CHECK(h.engine().book(c.engine.future).best_bid() == h.reference_future_book().best_bid());
    CHECK(h.engine().book(c.engine.stock).verify());
    CHECK(h.engine().book(c.engine.future).verify());
    std::remove(c.journal_path.c_str());
  }

  // --- determinism: two identical configs produce identical outcomes ---
  {
    auto c1 = small_cfg("full_run_det1.journal");
    auto c2 = small_cfg("full_run_det2.journal");
    std::remove(c1.journal_path.c_str());
    std::remove(c2.journal_path.c_str());
    driver::Harness h1(c1);
    driver::Harness h2(c2);
    const auto r1 = h1.run();
    const auto r2 = h2.run();
    CHECK(r1.orders_sent == r2.orders_sent);
    CHECK(h1.engine().portfolio().position(c1.engine.stock) ==
          h2.engine().portfolio().position(c2.engine.stock));
    CHECK(h1.engine().portfolio().position(c1.engine.future) ==
          h2.engine().portfolio().position(c2.engine.future));
    std::remove(c1.journal_path.c_str());
    std::remove(c2.journal_path.c_str());
  }

  RETURN_TEST_RESULT();
}
