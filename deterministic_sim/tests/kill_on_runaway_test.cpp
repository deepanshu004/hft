// Runaway-strategy circuit breaker (opt-in). A strategy bug floods orders; the Risk Manager
// rate-limits them; after N CONSECUTIVE rate rejections the engine AUTO-ARMS the kill switch and
// the desk halts. Deterministic on Driver 1: a FIXED clock keeps the 1-second rate window
// saturated, so once the limit is hit every further order is a Rate reject and the counter climbs
// straight to the trip threshold. This is the "repeated risk rejections -> kill" demo.
#include <cstdio>

#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

#include "md_helpers.hpp"

using namespace brindco;

namespace {
struct SinkLink : ExchangeLink {
  void send(const proto::OrderMessage&) override {}  // orders go nowhere; no reports, no fills
};

const InstrumentId STK{1};
const InstrumentId FUT{2};

// One opportunity: dislocate the future rich (fires the arb on the rising edge), then cancel it
// (edge drops below threshold, re-arming the debounce) so the NEXT call fires again. Two legs/fire.
void fire_once(TradingEngine& e, std::uint64_t& seq, std::uint64_t& oid) {
  const std::uint64_t rich = oid++;
  e.on_market_data(test::md_add(FUT, Side::Buy, rich, 250700, 100, seq++));  // rich -> fires
  e.on_market_data(test::md_cancel(FUT, Side::Buy, rich, 250700, seq++));    // clears -> re-arm
}
}  // namespace

int main() {
  const char* jpath = "kill_on_runaway.journal";
  std::remove(jpath);

  EngineConfig cfg;
  cfg.risk_limits.max_orders_per_sec = 2;      // tiny limit so the runaway hits the wall at once
  cfg.kill_on_consecutive_rate_rejects = 4;    // auto-trip after 4 consecutive rate rejections

  FileJournal jnl(jpath);
  SinkLink link;
  SimClock clk{Timestamp{1'000'000'000}};      // FIXED clock: the 1s rate window never drains
  TradingEngine eng(cfg, link, jnl, clk);

  std::uint64_t seq = 1, oid = 100;
  // Build a non-arb book: stock two-sided, future quoted but not rich (no signal during setup).
  eng.on_market_data(test::md_add(STK, Side::Buy, 1, 249995, 100, seq++));
  eng.on_market_data(test::md_add(STK, Side::Sell, 2, 250005, 100, seq++));
  eng.on_market_data(test::md_add(FUT, Side::Buy, 3, 250450, 100, seq++));
  eng.on_market_data(test::md_add(FUT, Side::Sell, 4, 250460, 100, seq++));
  CHECK(!eng.kill_armed());
  CHECK(eng.gateway().sent_count() == 0);

  // Opportunity 1: within the limit -> both legs admitted (2 orders reach the wire), streak resets.
  fire_once(eng, seq, oid);
  CHECK(eng.gateway().sent_count() == 2);
  CHECK(!eng.kill_armed());
  CHECK(eng.consecutive_rate_rejects() == 0);

  // Opportunity 2: window now saturated -> both legs Rate-rejected -> streak = 2, not yet tripped.
  fire_once(eng, seq, oid);
  CHECK(eng.gateway().sent_count() == 2);      // nothing new admitted
  CHECK(!eng.kill_armed());
  CHECK(eng.consecutive_rate_rejects() == 2);

  // Opportunity 3: two more Rate rejects -> streak hits 4 -> KILL AUTO-ARMS.
  fire_once(eng, seq, oid);
  CHECK(eng.kill_armed());                     // circuit breaker tripped
  CHECK(eng.gateway().sent_count() == 2);      // still only the first two ever reached the wire

  // Opportunity 4: the desk stays halted — no auto-recovery, nothing new gets out.
  fire_once(eng, seq, oid);
  CHECK(eng.kill_armed());
  CHECK(eng.gateway().sent_count() == 2);

  std::remove(jpath);
  RETURN_TEST_RESULT();
}
