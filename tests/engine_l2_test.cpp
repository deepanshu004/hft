// Phase C — the TradingEngine driven in L2 (async pipeline) mode, end to end. Proves the
// integration, not just the pipeline in isolation:
//   * an arbitrage opportunity fires and both legs are PUBLISHED to the pipeline (not sent on
//     the engine thread), then transmitted by the sender thread once durable;
//   * in-flight orders are RESERVED against the position limit, and the reservation is RELEASED
//     when fills arrive (fed on the engine thread — single-writer preserved);
//   * the journal the pipeline wrote replays to rebuild the exact state (recovery is unchanged).
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/async_output_pipeline.hpp>
#include <trading_system/trading_engine.hpp>

using namespace brindco;

namespace {

// The sender thread calls send(); the main thread only reads `sent` after drain() establishes a
// happens-before, so a plain reserved vector is safe (single writer until then).
struct RecordingLink : ExchangeLink {
  std::vector<std::uint64_t> sent;
  RecordingLink() { sent.reserve(64); }
  void send(const proto::OrderMessage& m) override { sent.push_back(m.clordid.value); }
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

}  // namespace

int main() {
  const std::string jpath = "engine_l2_test.journal";
  const std::string unused_path = "engine_l2_test_unused.journal";
  std::remove(jpath.c_str());
  std::remove(unused_path.c_str());

  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;  // stock=1, future=2; qty 10 per leg
  SimClock clock{Timestamp{0}};
  RecordingLink link;

  {
    FileJournal unused(unused_path);  // engine's journal_ is unused in L2 (events go to pipeline)
    auto pipe = std::make_unique<AsyncOutputPipeline>(jpath, link);
    TradingEngine engine(cfg, link, unused, clock);
    engine.set_output_pipeline(pipe.get());
    CHECK(engine.pipelined());

    std::uint64_t seq = 1;
    engine.on_market_data(add(stk, Side::Buy, 1, 249995, 100, seq++));
    engine.on_market_data(add(stk, Side::Sell, 2, 250005, 100, seq++));
    engine.on_market_data(add(fut, Side::Buy, 3, 250600, 100, seq++));
    clock.advance(Duration::micros(1));
    engine.on_market_data(add(fut, Side::Sell, 4, 250605, 100, seq++));  // fires: 2 legs published

    pipe->drain();  // both legs durable and transmitted

    CHECK(engine.gateway().sent_count() == 2);               // recorded sent on the engine thread
    CHECK(engine.oms().count(OrderState::Sent) == 2);
    CHECK(link.sent.size() == 2);                            // actually transmitted by the sender
    CHECK(engine.reserved_qty(stk) == 10);                   // in-flight reservation (no fills yet)
    CHECK(engine.reserved_qty(fut) == -10);

    // Fills arrive on the engine thread (single-writer): positions update, reservations release.
    for (std::uint64_t id = 1; id <= 2; ++id) {
      proto::ReportMessage r{};
      r.clordid = ClOrdId{id};
      r.type = proto::ReportType::Fill;
      r.fill_qty = Qty{10};
      r.fill_price = Price{250000};
      r.exec_id = id;
      engine.deliver_report(r);
    }
    engine.pump();
    pipe->drain();  // the OrderFilled events are journaled through the pipeline too

    CHECK(engine.oms().count(OrderState::Filled) == 2);
    CHECK(engine.portfolio().position(stk) == Qty{10});
    CHECK(engine.portfolio().position(fut) == Qty{-10});
    CHECK(engine.reserved_qty(stk) == 0);  // reservation fully released on fill
    CHECK(engine.reserved_qty(fut) == 0);
  }  // pipeline destroyed: journal thread fsynced everything, threads joined

  // Rebuild from the journal the pipeline wrote — replay is the same regardless of L1/L2.
  {
    FileJournal unused2(unused_path);
    RecordingLink link2;
    TradingEngine engine2(cfg, link2, unused2, clock);
    engine2.recover_from(jpath);

    CHECK(engine2.oms().count(OrderState::Filled) == 2);
    CHECK(engine2.portfolio().position(stk) == Qty{10});
    CHECK(engine2.portfolio().position(fut) == Qty{-10});
    CHECK(engine2.gateway().was_sent(ClOrdId{1}));  // exactly-once survives restart
    CHECK(engine2.gateway().was_sent(ClOrdId{2}));
    CHECK(engine2.recovery().in_flight_count() == 0);
  }

  std::remove(jpath.c_str());
  std::remove(unused_path.c_str());
  RETURN_TEST_RESULT();
}
