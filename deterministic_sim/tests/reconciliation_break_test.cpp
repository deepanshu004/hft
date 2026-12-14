// End-of-day reconciliation flags a deliberately injected break: a fill the broker executed
// but the engine never received (dropped delivery) leaves the two position records disagreeing.
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

#include <exchange_simulator/matching_engine.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/reconciliation.hpp>
#include <trading_system/trading_engine.hpp>

#include "md_helpers.hpp"

using namespace brindco;

namespace {
// The broker records every fill it executes; delivery of fills for `drop_fills_for` is dropped
// (the engine never learns of them), injecting a reconciliation break.
struct BrokerLink : ExchangeLink {
  sim::MatchingEngine& me;
  TradingEngine* eng = nullptr;
  std::unordered_map<std::uint32_t, std::int64_t> broker_pos;
  std::uint64_t drop_fills_for = 0;
  explicit BrokerLink(sim::MatchingEngine& m) : me(m) {}
  void send(const proto::OrderMessage& o) override {
    const auto rs = me.submit(o);
    for (const auto& r : rs) {
      const bool is_fill =
          r.type == proto::ReportType::Fill || r.type == proto::ReportType::PartialFill;
      if (is_fill) {
        const std::int64_t signed_q =
            (o.side == Side::Buy) ? r.fill_qty.value : -r.fill_qty.value;
        broker_pos[o.instrument.value] += signed_q;  // the broker always records the trade
        if (o.clordid.value == drop_fills_for) continue;  // ...but the engine never sees it
      }
      if (eng) eng->deliver_report(r);
    }
  }
};
}  // namespace

int main() {
  const std::string jpath = "reconciliation_break.journal";
  std::remove(jpath.c_str());
  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;
  SimClock clk{Timestamp{0}};

  sim::MatchingEngine exch;
  test::seed_liquidity(exch, stk, fut);
  FileJournal journal(jpath);
  BrokerLink link(exch);
  link.drop_fills_for = 2;  // the stock leg (legs[1]) is minted as ClOrdId 2
  TradingEngine eng(cfg, link, journal, clk);
  link.eng = &eng;

  std::uint64_t seq = 1;
  std::uint64_t oid = 1;
  test::feed_rich_arb(eng, stk, fut, seq, oid);

  // Engine saw only the future fill; the broker executed both.
  CHECK(eng.portfolio().position(fut) == Qty{-10});
  CHECK(eng.portfolio().position(stk) == Qty{0});     // stock fill dropped
  CHECK(link.broker_pos[fut.value] == -10);
  CHECK(link.broker_pos[stk.value] == 10);

  const std::unordered_map<std::uint32_t, std::int64_t> engine_pos = {
      {stk.value, eng.portfolio().position(stk).value},
      {fut.value, eng.portfolio().position(fut).value}};

  const auto breaks = Reconciliation::compare(engine_pos, link.broker_pos);
  CHECK(breaks.size() == 1);
  CHECK(breaks[0].instrument == stk);
  CHECK(breaks[0].engine == Qty{0});
  CHECK(breaks[0].exchange == Qty{10});

  std::remove(jpath.c_str());
  RETURN_TEST_RESULT();
}
