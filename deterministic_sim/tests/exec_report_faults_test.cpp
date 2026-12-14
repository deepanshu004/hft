// Execution reports that arrive twice or out of order must not corrupt state. The engine
// de-dups by ExecID (idempotent) and ignores stale reports that would downgrade an order.
#include <cstdio>
#include <string>
#include <vector>

#include <exchange_simulator/matching_engine.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

#include "md_helpers.hpp"

using namespace brindco;

namespace {
// Forwards reports to the engine and records them, so the test can replay faulty deliveries.
struct CapturingLink : ExchangeLink {
  sim::MatchingEngine& me;
  TradingEngine* eng = nullptr;
  std::vector<proto::ReportMessage> reports;
  explicit CapturingLink(sim::MatchingEngine& m) : me(m) {}
  void send(const proto::OrderMessage& o) override {
    const auto rs = me.submit(o);
    for (const auto& r : rs) {
      reports.push_back(r);
      if (eng) eng->deliver_report(r);
    }
  }
};
}  // namespace

int main() {
  const std::string jpath = "exec_report_faults.journal";
  std::remove(jpath.c_str());
  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;
  SimClock clk{Timestamp{0}};

  sim::MatchingEngine exch;
  test::seed_liquidity(exch, stk, fut);
  FileJournal journal(jpath);
  CapturingLink link(exch);
  TradingEngine eng(cfg, link, journal, clk);
  link.eng = &eng;

  std::uint64_t seq = 1;
  std::uint64_t oid = 1;
  test::feed_rich_arb(eng, stk, fut, seq, oid);

  const Qty fut_pos = eng.portfolio().position(fut);
  const Qty stk_pos = eng.portfolio().position(stk);
  CHECK(fut_pos == Qty{-10});
  CHECK(stk_pos == Qty{10});
  CHECK(eng.oms().count(OrderState::Filled) == 2);

  // Find a Fill report to abuse.
  proto::ReportMessage fill{};
  bool found = false;
  for (const auto& r : link.reports) {
    if (r.type == proto::ReportType::Fill) {
      fill = r;
      found = true;
      break;
    }
  }
  CHECK(found);

  // Duplicate delivery (same ExecID) -> de-duped, positions unchanged.
  eng.deliver_report(fill);
  eng.pump();
  CHECK(eng.portfolio().position(fut) == fut_pos);
  CHECK(eng.portfolio().position(stk) == stk_pos);

  // Out-of-order stale Ack (fresh ExecID) after the Fill -> must not downgrade the order.
  proto::ReportMessage stale_ack{};
  stale_ack.clordid = fill.clordid;
  stale_ack.type = proto::ReportType::Ack;
  stale_ack.exch_order = OrderId{12345};
  stale_ack.exec_id = 999999;
  eng.deliver_report(stale_ack);
  eng.pump();
  CHECK(eng.oms().get(fill.clordid)->state == OrderState::Filled);

  // A report for an unknown order is ignored (no crash).
  proto::ReportMessage ghost{};
  ghost.clordid = ClOrdId{999};
  ghost.type = proto::ReportType::Fill;
  ghost.fill_qty = Qty{5};
  ghost.exec_id = 888888;
  eng.deliver_report(ghost);
  eng.pump();

  std::remove(jpath.c_str());
  RETURN_TEST_RESULT();
}
