// Phase C — the TradingEngine driven in L3 (mmap journal + send-immediately) mode, end to end.
// Proves the integration:
//   * an arbitrage opportunity fires and both legs are PUBLISHED (event memcpy'd into the mmap
//     journal on the engine thread, order handed to the sender thread) — never sent inline;
//   * the sender transmits immediately, with NO durability gate, yet every event is page-cache
//     durable before its order goes out (write-ahead);
//   * in-flight orders are RESERVED against the limit and RELEASED as fills arrive (single-writer);
//   * the mmap log replays to rebuild the exact state (recovery), stopping at the preallocated
//     zero tail; and exchange reconciliation re-adopts a live order the journal never recorded —
//     the backstop for the L3 power-loss window.
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/mmap_output_pipeline.hpp>
#include <trading_system/reconciliation.hpp>
#include <trading_system/trading_engine.hpp>

using namespace brindco;

namespace {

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

MmapJournal::Config small_cfg() {
  MmapJournal::Config c;
  c.file_size = std::size_t{1} << 20;  // 1 MiB: fast, no 1 GiB prealloc in a test
  c.sync_interval_us = 500;
  c.sync_bytes = 4096;
  return c;
}

}  // namespace

int main() {
  const std::string jpath = "engine_l3_test.journal";
  const std::string unused_path = "engine_l3_test_unused.journal";
  std::remove(jpath.c_str());
  std::remove(unused_path.c_str());

  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;  // engine_id 0, stock=1, future=2; qty 10 per leg
  SimClock clock{Timestamp{0}};
  RecordingLink link;

  {
    FileJournal unused(unused_path);  // engine's journal_ is unused in L3 (events go to the pipeline)
    auto pipe = std::make_unique<MmapOutputPipeline>(jpath, link, small_cfg());
    TradingEngine engine(cfg, link, unused, clock);
    engine.set_mmap_pipeline(pipe.get());
    CHECK(engine.pipelined());

    std::uint64_t seq = 1;
    engine.on_market_data(add(stk, Side::Buy, 1, 249995, 100, seq++));
    engine.on_market_data(add(stk, Side::Sell, 2, 250005, 100, seq++));
    engine.on_market_data(add(fut, Side::Buy, 3, 250600, 100, seq++));
    clock.advance(Duration::micros(1));
    engine.on_market_data(add(fut, Side::Sell, 4, 250605, 100, seq++));  // fires: 2 legs published

    pipe->drain();  // both legs page-cache durable, transmitted, and device-synced

    CHECK(engine.gateway().sent_count() == 2);
    CHECK(engine.oms().count(OrderState::Sent) == 2);
    CHECK(link.sent.size() == 2);             // actually transmitted by the sender thread
    CHECK(engine.reserved_qty(stk) == 10);    // in-flight reservation (no fills yet)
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
    pipe->drain();

    CHECK(engine.oms().count(OrderState::Filled) == 2);
    CHECK(engine.portfolio().position(stk) == Qty{10});
    CHECK(engine.portfolio().position(fut) == Qty{-10});
    CHECK(engine.reserved_qty(stk) == 0);
    CHECK(engine.reserved_qty(fut) == 0);
  }  // pipeline destroyed: sender joined, journal final-synced + truncated to real length

  // Rebuild from the mmap log — replay stops at the magic/zero tail, not a plain EOF.
  {
    FileJournal unused2(unused_path);
    RecordingLink link2;
    TradingEngine engine2(cfg, link2, unused2, clock);
    engine2.recover_from_mmap(jpath);

    CHECK(engine2.oms().count(OrderState::Filled) == 2);
    CHECK(engine2.portfolio().position(stk) == Qty{10});
    CHECK(engine2.portfolio().position(fut) == Qty{-10});
    CHECK(engine2.gateway().was_sent(ClOrdId{1}));  // exactly-once survives restart
    CHECK(engine2.gateway().was_sent(ClOrdId{2}));
    CHECK(engine2.recovery().in_flight_count() == 0);

    // Exchange reconciliation. The venue reports order 1 (known, filled) and order 99 (a live,
    // partially filled order whose OrderSent never reached the device before a power loss). Only
    // 99 is missing from replayed state; reconcile must re-adopt it and leave 1 alone.
    std::vector<ExchangeOrder> venue;
    venue.push_back(ExchangeOrder{ClOrdId{1}, OrderId{10}, stk, Side::Buy, Price{250000}, Qty{10},
                                  Qty{10}});
    venue.push_back(ExchangeOrder{ClOrdId{99}, OrderId{77}, fut, Side::Sell, Price{250600}, Qty{10},
                                  Qty{4}});  // working: 4 of 10 filled at the venue

    const std::size_t adopted = engine2.reconcile_with_exchange(venue);
    CHECK(adopted == 1);                                   // only 99 was unknown
    CHECK(engine2.oms().get(ClOrdId{99}) != nullptr);      // re-adopted into the OMS
    CHECK(engine2.gateway().was_sent(ClOrdId{99}));        // marked sent -> never resent
    CHECK(engine2.oms().get(ClOrdId{99})->state == OrderState::PartiallyFilled);
    CHECK(engine2.portfolio().position(fut) == Qty{-10 - 4});  // -10 from order 2 + -4 adopted fill
    CHECK(engine2.recovery().in_flight_count() == 1);      // 99 is live/in-flight again

    // Order 1 was not disturbed (still terminal, no duplicate).
    CHECK(engine2.oms().count(OrderState::Filled) == 2);
  }

  std::remove(jpath.c_str());
  std::remove(unused_path.c_str());
  RETURN_TEST_RESULT();
}
