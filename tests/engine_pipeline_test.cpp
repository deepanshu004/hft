// Cross-app end-to-end: drive the engine with market data through the full pipeline
// (handler -> book -> strategy -> OMS -> risk -> kill -> gateway -> in-process exchange),
// then prove the journal rebuilds the exact state, exactly-once holds, and kill blocks sends.
// This is the precursor to Driver 1 (deterministic_sim).
#include <cstdio>
#include <string>

#include <exchange_simulator/matching_engine.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

using namespace brindco;

namespace {
struct InProcLink : ExchangeLink {
  sim::MatchingEngine& me;
  TradingEngine* eng = nullptr;
  explicit InProcLink(sim::MatchingEngine& m) : me(m) {}
  void send(const proto::OrderMessage& o) override {
    const auto reports = me.submit(o);
    for (const auto& r : reports) eng->deliver_report(r);
  }
};

proto::MdMessage add(InstrumentId inst, Side s, std::uint64_t oid, std::int64_t px,
                     std::int64_t qty, std::uint64_t seq) {
  proto::MdMessage m{};
  m.channel = ChannelId{1};
  m.seq = SeqNum{seq};
  m.instrument = inst;
  m.type = proto::MdType::Add;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  m.qty = Qty{qty};
  return m;
}
proto::MdMessage cancel(InstrumentId inst, Side s, std::uint64_t oid, std::int64_t px,
                        std::uint64_t seq) {
  proto::MdMessage m{};
  m.channel = ChannelId{1};
  m.seq = SeqNum{seq};
  m.instrument = inst;
  m.type = proto::MdType::Cancel;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  return m;
}
}  // namespace

int main() {
  const std::string jpath = "engine_pipeline_test.journal";
  std::remove(jpath.c_str());

  const InstrumentId stk{1};
  const InstrumentId fut{2};

  // Exchange holds liquidity at the prices the arbitrage legs will hit.
  sim::MatchingEngine exch;
  exch.book(stk).add(OrderId{9001}, Side::Sell, Price{250005}, Qty{1000});  // buy-stock @250005
  exch.book(fut).add(OrderId{9002}, Side::Buy, Price{250600}, Qty{1000});   // sell-future @250600

  EngineConfig cfg;  // stock=1, future=2; basis 500, threshold 50, qty 10
  SimClock clock{Timestamp{0}};

  // --- live run ---
  {
    FileJournal journal(jpath);
    InProcLink link(exch);
    TradingEngine engine(cfg, link, journal, clock);
    link.eng = &engine;

    std::uint64_t seq = 1;
    engine.on_market_data(add(stk, Side::Buy, 1, 249995, 100, seq++));
    engine.on_market_data(add(stk, Side::Sell, 2, 250005, 100, seq++));
    engine.on_market_data(add(fut, Side::Buy, 3, 250600, 100, seq++));
    clock.advance(Duration::micros(1));
    engine.on_market_data(add(fut, Side::Sell, 4, 250605, 100, seq++));  // completes tops -> fires

    // Both legs filled: short future 10, long stock 10.
    CHECK(engine.portfolio().position(fut) == Qty{-10});
    CHECK(engine.portfolio().position(stk) == Qty{10});
    CHECK(engine.oms().count(OrderState::Filled) == 2);
    CHECK(engine.gateway().sent_count() == 2);
    CHECK(engine.recovery().in_flight_count() == 0);

    // --- kill switch blocks new orders ---
    engine.arm_kill();
    CHECK(engine.kill_armed());
    // Close the opportunity (empty future book resets the strategy debounce), then re-open it.
    engine.on_market_data(cancel(fut, Side::Buy, 3, 250600, seq++));
    engine.on_market_data(cancel(fut, Side::Sell, 4, 250605, seq++));
    engine.on_market_data(add(fut, Side::Buy, 7, 250700, 100, seq++));
    engine.on_market_data(add(fut, Side::Sell, 8, 250705, 100, seq++));  // edge 195 -> fires

    // Orders were created but rejected by the kill switch; nothing new was sent.
    CHECK(engine.gateway().sent_count() == 2);
    CHECK(engine.oms().count(OrderState::Rejected) == 2);
    CHECK(engine.oms().count(OrderState::Filled) == 2);
  }

  // --- restart: rebuild from the journal alone ---
  {
    FileJournal journal2(jpath);
    InProcLink link2(exch);
    TradingEngine engine2(cfg, link2, journal2, clock);
    link2.eng = &engine2;
    engine2.recover_from(jpath);

    CHECK(engine2.oms().count(OrderState::Filled) == 2);
    CHECK(engine2.oms().count(OrderState::Rejected) == 2);
    CHECK(engine2.portfolio().position(fut) == Qty{-10});
    CHECK(engine2.portfolio().position(stk) == Qty{10});
    CHECK(engine2.kill_armed());  // kill state survived the restart
    CHECK(engine2.recovery().in_flight_count() == 0);
    // Exactly-once: the two live orders are marked already-sent, so a replay never re-sends.
    CHECK(engine2.gateway().was_sent(ClOrdId{1}));
    CHECK(engine2.gateway().was_sent(ClOrdId{2}));
  }

  std::remove(jpath.c_str());
  RETURN_TEST_RESULT();
}
