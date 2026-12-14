// The kill switch stops the firm: it cancels open orders and blocks new ones. We measure how
// long the stop takes and confirm no new orders leave afterwards.
#include <chrono>
#include <cstdio>
#include <string>

#include <deterministic_sim/inprocess_exchange_link.hpp>
#include <exchange_simulator/matching_engine.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

#include "md_helpers.hpp"

using namespace brindco;

int main() {
  const std::string jpath = "kill_timing.journal";
  std::remove(jpath.c_str());
  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;
  SimClock clk{Timestamp{0}};

  // No seeded liquidity -> the engine's marketable orders are acked and rest (Working).
  sim::MatchingEngine exch;
  FileJournal journal(jpath);
  driver::InProcessExchangeLink link(exch);
  TradingEngine eng(cfg, link, journal, clk);
  link.set_engine(&eng);

  std::uint64_t seq = 1;
  std::uint64_t oid = 1;
  test::feed_rich_arb(eng, stk, fut, seq, oid);
  CHECK(eng.oms().open_orders().size() == 2);

  // Measure the stop.
  const auto t0 = std::chrono::steady_clock::now();
  eng.arm_kill();
  const auto t1 = std::chrono::steady_clock::now();
  const auto us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

  CHECK(eng.kill_armed());
  CHECK(eng.oms().open_orders().empty());  // all open orders canceled
  std::fprintf(stderr, "[kill] stopped 2 open orders in %lld us\n", static_cast<long long>(us));

  // New orders are blocked while armed: close + reopen the arb, nothing new is sent.
  const std::size_t sent_before = eng.gateway().sent_count();
  const std::size_t rejected_before = eng.oms().count(OrderState::Rejected);
  eng.on_market_data(test::md_cancel(fut, Side::Buy, 3, 250700, seq++));
  eng.on_market_data(test::md_cancel(fut, Side::Sell, 4, 250705, seq++));
  eng.on_market_data(test::md_add(fut, Side::Buy, oid++, 250800, 100, seq++));
  eng.on_market_data(test::md_add(fut, Side::Sell, oid++, 250805, 100, seq++));

  CHECK(eng.gateway().sent_count() == sent_before);                 // nothing new left
  CHECK(eng.oms().count(OrderState::Rejected) > rejected_before);   // blocked orders recorded

  std::remove(jpath.c_str());
  RETURN_TEST_RESULT();
}
