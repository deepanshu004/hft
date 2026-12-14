// Exactly-once across a crash mid-flight: an order is sent (OrderSent journaled durably) but
// the engine crashes before the ack/fill is processed. On restart the engine must NOT blindly
// resend (never double), and must flag the order as in-flight for a TCP-2 query (never lose).
#include <cstdio>
#include <string>

#include <exchange_simulator/matching_engine.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

#include "md_helpers.hpp"

using namespace brindco;

namespace {
// Submits to the exchange but drops the reports — models a crash before the engine handles
// the ack/fill. The order reaches the market; no terminal event is journaled.
struct LossyLink : ExchangeLink {
  sim::MatchingEngine& me;
  std::size_t sends = 0;
  explicit LossyLink(sim::MatchingEngine& m) : me(m) {}
  void send(const proto::OrderMessage& o) override {
    (void)me.submit(o);
    ++sends;
  }
};
}  // namespace

int main() {
  const std::string jpath = "exactly_once_crash.journal";
  std::remove(jpath.c_str());
  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;
  SimClock clk{Timestamp{0}};

  // --- mid-flight: both legs sent, reports lost, then "crash" ---
  {
    sim::MatchingEngine exch;
    test::seed_liquidity(exch, stk, fut);
    FileJournal journal(jpath);
    LossyLink link(exch);
    TradingEngine eng(cfg, link, journal, clk);

    std::uint64_t seq = 1;
    std::uint64_t oid = 1;
    test::feed_rich_arb(eng, stk, fut, seq, oid);

    CHECK(link.sends == 2);                           // both legs reached the market
    CHECK(eng.oms().count(OrderState::Sent) == 2);    // stuck awaiting ack
    CHECK(eng.recovery().in_flight_count() == 2);
  }

  // --- restart: rebuild from the journal ---
  {
    sim::MatchingEngine exch2;
    FileJournal journal2(jpath);
    LossyLink link2(exch2);
    TradingEngine eng2(cfg, link2, journal2, clk);
    eng2.recover_from(jpath);

    // Never blind-resend: the live orders are seeded into the already-sent set.
    CHECK(eng2.gateway().was_sent(ClOrdId{1}));
    CHECK(eng2.gateway().was_sent(ClOrdId{2}));
    // Never lose: they are flagged in-flight, to be resolved by querying the exchange.
    CHECK(eng2.recovery().in_flight_count() == 2);
    // Recovery issues no sends.
    CHECK(link2.sends == 0);
  }

  std::remove(jpath.c_str());
  RETURN_TEST_RESULT();
}
