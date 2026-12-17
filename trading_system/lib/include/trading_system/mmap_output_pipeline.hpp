#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

#include <journal/mmap_journal.hpp>
#include <pipeline/spsc_ring.hpp>
#include <shared/protocol/messages.hpp>
#include <telemetry/histogram.hpp>
#include <trading_system/engine_event.hpp>
#include <trading_system/ports/exchange_link.hpp>

namespace brindco {

// L3 — mmap journal + send-immediately output path.
//
// The engine thread calls publish_*(): it memcpys the event into the mmap journal (write-ahead,
// ~100 ns, now page-cache durable) and, for an order, pushes it onto a lock-free SPSC ring. It
// then returns — it never fsyncs and never touches the network. Two things run on their own
// threads, neither on the order path:
//
//   Network Sender : pops orders off the ring and transmits them IMMEDIATELY. There is NO
//                    durability gate (unlike L2): the order is already page-cache durable from
//                    the engine-thread append, so it survives a process crash, and the device
//                    sync is left to the journal's own thread.
//   msync thread   : owned by MmapJournal; batches device syncs. (See mmap_journal.hpp.)
//
// The contract this buys — and its price — is stated once, here: an order is page-cache durable
// before it is sent (survives a process crash), NOT device durable (a power loss can lose the
// un-synced tail). Exchange reconciliation (reconciliation.hpp) closes that window on restart.
class MmapOutputPipeline {
 public:
  struct Metrics {
    Histogram tick_to_wire;          // tick arrival -> link.send, per order (ns)
    Histogram journal_append;        // cost of the engine-thread mmap append, per event (ns)
    std::uint64_t appended = 0;      // events written to the journal
    std::uint64_t sent = 0;          // orders transmitted
    std::uint64_t send_failures = 0; // transmissions the link rejected/threw on
    std::uint64_t backpressure = 0;  // publishes that had to wait for a ring slot
  };

  MmapOutputPipeline(std::string journal_path, ExchangeLink& link, MmapJournal::Config jcfg);
  MmapOutputPipeline(std::string journal_path, ExchangeLink& link)
      : MmapOutputPipeline(std::move(journal_path), link, MmapJournal::Config{}) {}
  ~MmapOutputPipeline();

  MmapOutputPipeline(const MmapOutputPipeline&) = delete;
  MmapOutputPipeline& operator=(const MmapOutputPipeline&) = delete;

  // Engine thread. Write-ahead the event to the journal (memcpy). Returns the journal byte offset
  // at which the record ends — its durability position.
  std::uint64_t publish_journal_only(std::uint64_t seq, const EngineEvent& ev);

  // Engine thread. Write-ahead the event (page-cache durable), THEN hand the order to the sender.
  // The append happens-before the push, so the sender only ever transmits a journaled order.
  std::uint64_t publish_order(std::uint64_t seq, const EngineEvent& ev,
                              const proto::OrderMessage& order, std::uint64_t tick_arrival_ns);

  // Durability watermarks, in journal bytes. cached = survives process crash; synced = on device.
  std::uint64_t cached_bytes() const { return journal_.cached_bytes(); }
  std::uint64_t synced_bytes() const { return journal_.synced_bytes(); }
  void wait_synced(std::uint64_t byte_off) { journal_.wait_synced(byte_off); }

  // Block until every order pushed so far has been transmitted and every byte is device-synced.
  void drain();

  void enable_metrics(bool on, std::size_t reserve_n = 0);
  const Metrics& metrics() const { return metrics_; }
  const MmapJournal& journal() const { return journal_; }

 private:
  struct SendItem {
    proto::OrderMessage order{};
    std::uint64_t tick_arrival_ns = 0;
  };
  static_assert(std::is_trivially_copyable_v<SendItem>, "SendItem must ride a plain ring");

  void sender_run();

  static constexpr std::size_t kSendCapacity = 1u << 15;  // 32768 orders in flight to the sender

  MmapJournal journal_;
  ExchangeLink& link_;
  pipeline::SpscRing<SendItem, kSendCapacity> send_ring_;

  std::uint64_t pushed_total_ = 0;              // orders pushed (engine thread only)
  std::atomic<std::uint64_t> sent_total_{0};    // orders the sender has handled

  std::thread sender_thread_;
  std::atomic<bool> stop_{false};
  bool metrics_enabled_ = false;
  Metrics metrics_;
};

}  // namespace brindco
