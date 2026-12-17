// The inbound report path is now a lock-free SPSC ring. This proves it works CROSS-THREAD the
// way the networked driver uses it: a separate producer thread hands execution reports to the
// engine via deliver_report() (touching only the ring), while the engine thread drains them with
// pump() (the sole mutator of engine state). No mutex, no lost or duplicated report.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <string>
#include <thread>

#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

using namespace brindco;

namespace {
struct SinkLink : ExchangeLink {
  void send(const proto::OrderMessage&) override {}  // no auto-reports; we inject them ourselves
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
  const std::string jpath = "report_ingress_test.journal";
  std::remove(jpath.c_str());

  const InstrumentId stk{1};
  const InstrumentId fut{2};
  EngineConfig cfg;
  SimClock clock{Timestamp{0}};

  FileJournal journal(jpath);
  SinkLink link;
  TradingEngine engine(cfg, link, journal, clock);  // L1 path; sink link leaves orders in Sent

  std::uint64_t seq = 1;
  engine.on_market_data(add(stk, Side::Buy, 1, 249995, 100, seq++));
  engine.on_market_data(add(stk, Side::Sell, 2, 250005, 100, seq++));
  engine.on_market_data(add(fut, Side::Buy, 3, 250600, 100, seq++));
  clock.advance(Duration::micros(1));
  engine.on_market_data(add(fut, Side::Sell, 4, 250605, 100, seq++));  // fires: 2 legs sent

  CHECK(engine.gateway().sent_count() == 2);
  CHECK(engine.oms().count(OrderState::Sent) == 2);

  // A separate thread is the single producer of reports; the engine thread is the consumer.
  std::atomic<bool> go{false};
  std::thread producer([&] {
    while (!go.load(std::memory_order_acquire)) { /* spin to start together */ }
    for (std::uint64_t id = 1; id <= 2; ++id) {
      proto::ReportMessage r{};
      r.clordid = ClOrdId{id};
      r.type = proto::ReportType::Fill;
      r.fill_qty = Qty{10};
      r.fill_price = Price{250000};
      r.exec_id = id;
      engine.deliver_report(r);  // producer touches only the ring
    }
  });

  go.store(true, std::memory_order_release);
  while (engine.oms().count(OrderState::Filled) < 2) engine.pump();  // consumer drains + applies
  producer.join();
  engine.pump();  // nothing left, but prove it is idempotent/empty-safe

  CHECK(engine.oms().count(OrderState::Filled) == 2);
  CHECK(engine.portfolio().position(stk) == Qty{10});
  CHECK(engine.portfolio().position(fut) == Qty{-10});

  std::remove(jpath.c_str());
  RETURN_TEST_RESULT();
}
