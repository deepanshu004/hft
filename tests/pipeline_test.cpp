// Phase B — AsyncOutputPipeline: the L2 async output path (journal thread + sender thread).
// Asserts the invariants that make it safe to take durability and the network off the engine
// thread:
//   * durable-before-send: at the instant the sender transmits an order, that order's journal
//     record is already fsynced (the watermark has passed it).
//   * lossless, in-order journaling: one frame per published command, sequences contiguous.
//   * in-order transmission and a correct drain().
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>
#include <trading_system/async_output_pipeline.hpp>
#include <trading_system/engine_event.hpp>

using namespace brindco;

namespace {

// Captures every transmitted order and the durability watermark observed at the moment of the
// send, so the test can check durable-before-send directly rather than by timing.
struct RecordingLink : ExchangeLink {
  const AsyncOutputPipeline* pipe = nullptr;
  std::vector<std::uint64_t> clordids;        // in transmission order
  std::vector<std::int64_t> durable_at_send;  // watermark when each was sent

  RecordingLink() {
    clordids.reserve(1u << 20);
    durable_at_send.reserve(1u << 20);
  }
  void send(const proto::OrderMessage& m) override {
    durable_at_send.push_back(pipe->durable_seq());
    clordids.push_back(m.clordid.value);
  }
};

OutboundCommand order_cmd(std::uint64_t jseq, std::uint64_t clordid) {
  OutboundCommand c{};
  c.journal_seq = jseq;
  c.event.type = EventType::OrderSent;
  c.event.clordid = clordid;
  c.event.ts = static_cast<std::int64_t>(jseq);
  c.has_order = true;
  c.order.clordid = ClOrdId{clordid};
  c.order.type = proto::OrdMsgType::New;
  return c;
}

OutboundCommand journal_only_cmd(std::uint64_t jseq, EventType t) {
  OutboundCommand c{};
  c.journal_seq = jseq;
  c.event.type = t;
  c.event.ts = static_cast<std::int64_t>(jseq);
  return c;
}

}  // namespace

int main() {
  const std::string path = "pipeline_test.journal";
  std::remove(path.c_str());

  RecordingLink link;
  constexpr std::uint64_t kOrders = 200000;

  {
    auto pipe = std::make_unique<AsyncOutputPipeline>(path, link);
    link.pipe = pipe.get();

    std::uint64_t jseq = 0;
    std::vector<std::int64_t> order_ring_seq;  // ring seq of each order, in publish order
    order_ring_seq.reserve(kOrders);

    // Mirror the engine: a journal-only OrderCreated, then an order-bearing OrderSent per order.
    for (std::uint64_t i = 0; i < kOrders; ++i) {
      pipe->publish(journal_only_cmd(jseq++, EventType::OrderCreated));
      const std::int64_t s = pipe->publish(order_cmd(jseq++, 5000 + i));
      order_ring_seq.push_back(s);
    }

    pipe->drain();

    const std::int64_t pub = pipe->published_seq();
    CHECK(pipe->durable_seq() == pub);  // everything published is durable
    CHECK(pipe->sent_seq() == pub);     // ...and handled by the sender

    CHECK(link.clordids.size() == kOrders);
    bool durable_before_send = true, in_order = true;
    for (std::uint64_t i = 0; i < kOrders; ++i) {
      if (link.durable_at_send[i] < order_ring_seq[i]) durable_before_send = false;
      if (link.clordids[i] != 5000 + i) in_order = false;
    }
    CHECK(durable_before_send);
    CHECK(in_order);
  }  // pipeline destroyed: threads joined, fd closed

  // The on-disk journal holds exactly one frame per published command (2 per order), contiguous.
  std::uint64_t replayed = 0, last_seq = 0;
  bool seq_contiguous = true, first = true;
  FileJournal::replay(path, [&](const JournalRecord& rec) {
    if (!first && rec.seq != last_seq + 1) seq_contiguous = false;
    last_seq = rec.seq;
    first = false;
    ++replayed;
  });
  CHECK(replayed == 2 * kOrders);
  CHECK(seq_contiguous);

  std::remove(path.c_str());
  RETURN_TEST_RESULT();
}
