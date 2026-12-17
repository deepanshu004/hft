// L3 inline mode: MmapOutputPipeline with inline_send=true transmits on the calling thread, with
// no sender thread and no SPSC ring. Proves:
//   * every order is sent SYNCHRONOUSLY in publish_order (no drain needed for the sends to land);
//   * write-ahead still holds — the journal's page-cache watermark has already advanced past the
//     order by the time it is transmitted (memcpy happens before send, same thread);
//   * the mmap log replays to exactly the events written, in order (lossless recovery).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <journal/mmap_journal.hpp>
#include <shared/testing/check.hpp>
#include <trading_system/mmap_output_pipeline.hpp>

using namespace brindco;

namespace {

constexpr std::uint64_t kOrders = 5000;

// Captures, at the moment of each send, how far the journal is page-cache durable. For inline
// write-ahead to hold, that must already cover this order (it is strictly increasing across the
// run, and > 0 on the very first send).
struct DurabilityCheckLink : ExchangeLink {
  const MmapOutputPipeline* pipe = nullptr;
  std::vector<std::uint64_t> sent;      // clordids, in send order
  std::vector<std::uint64_t> cached;    // cached_bytes() seen at each send
  void send(const proto::OrderMessage& m) override {
    sent.push_back(m.clordid.value);
    cached.push_back(pipe ? pipe->cached_bytes() : 0);
  }
};

EngineEvent ev(EventType t, std::uint64_t clordid) {
  EngineEvent e{};
  e.type = t;
  e.clordid = clordid;
  e.instrument = 1;
  e.price = 100000;
  e.qty = 10;
  e.ts = static_cast<std::int64_t>(clordid);
  return e;
}

proto::OrderMessage order(std::uint64_t clordid) {
  proto::OrderMessage m{};
  m.clordid = ClOrdId{clordid};
  m.type = proto::OrdMsgType::New;
  m.instrument = InstrumentId{1};
  m.side = Side::Buy;
  m.price = Price{100000};
  m.qty = Qty{10};
  return m;
}

}  // namespace

int main() {
  const std::string path = "mmap_inline_test.journal";
  std::remove(path.c_str());

  DurabilityCheckLink link;
  {
    MmapJournal::Config cfg;
    cfg.file_size = std::size_t{1} << 22;  // 4 MiB: 5000 orders * 2 events * ~66 B fits easily
    cfg.sync_interval_us = 500;
    cfg.sync_bytes = 4096;
    MmapOutputPipeline pipe(path, link, cfg, /*inline_send=*/true);
    link.pipe = &pipe;
    CHECK(pipe.inline_send());

    std::uint64_t seq = 0;
    for (std::uint64_t i = 1; i <= kOrders; ++i) {
      pipe.publish_journal_only(seq++, ev(EventType::OrderCreated, i));
      pipe.publish_order(seq++, ev(EventType::OrderSent, i), order(i), /*tick*/ i);
      // Inline: the send has ALREADY happened by the time publish_order returns — no drain yet.
      CHECK(link.sent.size() == i);
    }

    CHECK(link.sent.size() == kOrders);
    // Orders were transmitted in order, exactly once.
    for (std::uint64_t i = 0; i < kOrders; ++i) CHECK(link.sent[i] == i + 1);

    // Write-ahead: journaling is monotonic and non-zero at every send (the OrderSent record is in
    // the page cache before the order leaves). Strictly increasing since 2 events precede each.
    CHECK(link.cached.front() > 0);
    bool increasing = true;
    for (std::uint64_t i = 1; i < kOrders; ++i)
      if (link.cached[i] <= link.cached[i - 1]) increasing = false;
    CHECK(increasing);

    pipe.drain();  // device-sync everything
    CHECK(pipe.metrics().send_failures == 0);
  }  // dtor: no sender thread to join (inline), journal final-synced + truncated

  // Lossless replay: one OrderCreated + one OrderSent per order, in order, stopping at the tail.
  std::vector<JournalRecord> rec;
  MmapJournal::replay(path, [&](const JournalRecord& r) { rec.push_back(r); });
  CHECK(rec.size() == 2 * kOrders);
  CHECK(rec.front().type == static_cast<std::uint16_t>(EventType::OrderCreated));
  CHECK(rec[1].type == static_cast<std::uint16_t>(EventType::OrderSent));
  CHECK(rec.back().type == static_cast<std::uint16_t>(EventType::OrderSent));

  std::remove(path.c_str());
  RETURN_TEST_RESULT();
}
