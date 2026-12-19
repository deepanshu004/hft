// Market-data gap recovery, duplicate drop, and the strategy sync-gate — proven on Driver 1.
// The MarketDataHandler is the single owner of sequence/dup/gap detection; the engine orchestrates
// recovery through the RecoveryLink port (here the in-process stream) and refuses to trade a book
// with an open gap. These are the authoritative counterparts of the failures the review injects.
#include <cstdio>
#include <vector>

#include <deterministic_sim/inprocess_exchange_link.hpp>
#include <deterministic_sim/inprocess_recovery_link.hpp>
#include <exchange_simulator/matching_engine.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/order_book.hpp>
#include <trading_system/trading_engine.hpp>

#include "md_helpers.hpp"

using namespace brindco;

namespace {

// A stock-only stream (seq 1..6, contiguous) so the strategy never fires and the book is the only
// thing under test. Mixed Add / Cancel so order matters.
std::vector<proto::MdMessage> book_stream() {
  const InstrumentId stk{1};
  return {
      test::md_add(stk, Side::Buy, 1, 1000, 5, 1),
      test::md_add(stk, Side::Sell, 2, 1010, 5, 2),
      test::md_add(stk, Side::Buy, 3, 1001, 3, 3),
      test::md_add(stk, Side::Sell, 4, 1009, 3, 4),
      test::md_cancel(stk, Side::Buy, 3, 1001, 5),
      test::md_add(stk, Side::Buy, 5, 1002, 2, 6),
  };
}

}  // namespace

int main() {
  const InstrumentId stock{1};

  // --- 1. A mid-stream gap is recovered; the engine book matches an in-order replay ---
  {
    const auto stream = book_stream();
    OrderBook reference;
    for (const auto& m : stream) reference.apply(m);  // ground truth: all six, in order

    sim::MatchingEngine exch;
    driver::InProcessExchangeLink link(exch);
    FileJournal jnl("gap_recovery_1.journal");
    SimClock clk{Timestamp{0}};
    TradingEngine eng(EngineConfig{}, link, jnl, clk);
    link.set_engine(&eng);
    driver::InProcessRecoveryLink rl(stream);
    eng.set_recovery_link(&rl);

    eng.on_market_data(stream[0]);  // seq 1
    eng.on_market_data(stream[1]);  // seq 2
    // seq 3 is "dropped" — not delivered
    eng.on_market_data(stream[3]);  // seq 4 -> gap [3,3] -> engine recovers seq 3, then applies 4
    eng.on_market_data(stream[4]);  // seq 5
    eng.on_market_data(stream[5]);  // seq 6

    CHECK(eng.gaps_detected() == 1);
    CHECK(eng.md_recovered() == 1);
    CHECK(eng.feed_in_sync());
    CHECK(eng.book(stock).live_orders() == reference.live_orders());
    CHECK(eng.book(stock).best_bid() == reference.best_bid());
    CHECK(eng.book(stock).best_ask() == reference.best_ask());
    CHECK(eng.book(stock).verify());
    std::remove("gap_recovery_1.journal");
  }

  // --- 2. A duplicate / stale sequence is dropped and leaves the book untouched ---
  {
    const auto stream = book_stream();
    sim::MatchingEngine exch;
    driver::InProcessExchangeLink link(exch);
    FileJournal jnl("gap_recovery_2.journal");
    SimClock clk{Timestamp{0}};
    TradingEngine eng(EngineConfig{}, link, jnl, clk);
    link.set_engine(&eng);
    driver::InProcessRecoveryLink rl(stream);
    eng.set_recovery_link(&rl);

    for (const auto& m : stream) eng.on_market_data(m);  // seq 1..6 in order
    const auto live_before = eng.book(stock).live_orders();
    const auto bid_before = eng.book(stock).best_bid();

    eng.on_market_data(stream[1]);  // re-deliver seq 2 (now stale) -> dropped, no double-add
    CHECK(eng.book(stock).live_orders() == live_before);
    CHECK(eng.book(stock).best_bid() == bid_before);
    CHECK(eng.gaps_detected() == 0);
    std::remove("gap_recovery_2.journal");
  }

  // --- 3. The strategy is BLOCKED while a gap is open, and resumes once the feed is synced ---
  // A seven-message stream: 1..6 set up a non-arb book; seq 7 dislocates the future rich (would
  // fire the arb). We deliver 1..4, skip 5 and 6, then deliver 7 -> gap [5,6]. With no recovery
  // link the gap stays open, so even though applying seq 7 makes the book *look* tradeable, the
  // strategy is suppressed and nothing is sent. With a recovery link the gap heals and it fires.
  {
    const InstrumentId stk{1}, fut{2};
    const std::vector<proto::MdMessage> s = {
        test::md_add(stk, Side::Buy, 1, 249995, 100, 1),
        test::md_add(stk, Side::Sell, 2, 250005, 100, 2),
        test::md_add(fut, Side::Buy, 3, 250490, 100, 3),   // future bid, not rich -> no arb
        test::md_add(fut, Side::Sell, 4, 250500, 100, 4),  // future ask
        test::md_add(stk, Side::Buy, 5, 249990, 50, 5),    // filler
        test::md_cancel(stk, Side::Buy, 5, 249990, 6),     // filler (cancels seq 5)
        test::md_add(fut, Side::Buy, 6, 250700, 100, 7),   // future now rich -> arb would fire
    };

    // (a) gap NOT recovered -> strategy gated -> no orders
    {
      sim::MatchingEngine exch;
      test::seed_liquidity(exch, stk, fut);
      driver::InProcessExchangeLink link(exch);
      FileJournal jnl("gap_recovery_3a.journal");
      SimClock clk{Timestamp{0}};
      TradingEngine eng(EngineConfig{}, link, jnl, clk);
      link.set_engine(&eng);
      // deliberately NO recovery link attached
      eng.on_market_data(s[0]);
      eng.on_market_data(s[1]);
      eng.on_market_data(s[2]);
      eng.on_market_data(s[3]);
      // skip seq 5 and 6
      eng.on_market_data(s[6]);  // seq 7 -> gap [5,6], unrecovered
      CHECK(eng.gaps_detected() == 1);
      CHECK(!eng.feed_in_sync());               // feed known-incomplete
      CHECK(eng.gateway().sent_count() == 0);   // strategy blocked: nothing traded on a stale book
      std::remove("gap_recovery_3a.journal");
    }

    // (b) same gap, WITH a recovery link -> heals -> strategy fires
    {
      sim::MatchingEngine exch;
      test::seed_liquidity(exch, stk, fut);
      driver::InProcessExchangeLink link(exch);
      FileJournal jnl("gap_recovery_3b.journal");
      SimClock clk{Timestamp{0}};
      TradingEngine eng(EngineConfig{}, link, jnl, clk);
      link.set_engine(&eng);
      driver::InProcessRecoveryLink rl(s);
      eng.set_recovery_link(&rl);
      eng.on_market_data(s[0]);
      eng.on_market_data(s[1]);
      eng.on_market_data(s[2]);
      eng.on_market_data(s[3]);
      eng.on_market_data(s[6]);  // seq 7 -> gap [5,6] -> recovered -> back in sync -> arb fires
      CHECK(eng.gaps_detected() == 1);
      CHECK(eng.md_recovered() == 2);           // seq 5 and 6 backfilled
      CHECK(eng.feed_in_sync());
      CHECK(eng.gateway().sent_count() == 2);   // both arb legs sent
      std::remove("gap_recovery_3b.journal");
    }
  }

  RETURN_TEST_RESULT();
}
