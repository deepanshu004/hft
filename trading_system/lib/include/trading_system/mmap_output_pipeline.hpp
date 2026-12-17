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
// ~100 ns, now page-cache durable) and then transmits the order. It never fsyncs. Two sub-modes:
//
//   async  (default): publish_order pushes the order onto a lock-free SPSC ring; a dedicated
//                     Network Sender thread pops and transmits it IMMEDIATELY (no durability
//                     gate — the order is already page-cache durable). Keeps the engine free of
//                     the network, at the cost of a cross-thread handoff whose tail is a sender
//                     wakeup when the sender has gone idle.
//   inline (opt-in) : publish_order transmits the order ON THE ENGINE THREAD, right after the
//                     memcpy — no ring, no sender thread. Removes the handoff (and its wakeup
//                     tail), so tick->wire collapses to the engine's own latency — but the engine
//                     now wears the send cost and BLOCKS on it. Correct only when the link is
//                     cheap/non-blocking (in-process, or a non-blocking / kernel-bypass socket);
//                     on a blocking socket a full send buffer stalls the whole decision loop.
//
//   msync thread   : owned by MmapJournal in both modes; batches device syncs. (mmap_journal.hpp.)
//
// The durability contract, both modes: an order is page-cache durable before it is sent (survives
// a process crash), NOT device durable (a power loss can lose the un-synced tail). Exchange
// reconciliation (reconciliation.hpp) closes that window on restart. Write-ahead holds in inline
// mode too, because the memcpy happens before the send, on the same thread.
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

  // inline_send=false -> async (dedicated sender thread). inline_send=true -> send on the engine
  // thread, no ring, no sender thread (see the class comment for when that is safe/fast).
  MmapOutputPipeline(std::string journal_path, ExchangeLink& link, MmapJournal::Config jcfg,
                     bool inline_send = false);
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
  bool inline_send() const { return inline_send_; }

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

  std::uint64_t pushed_total_ = 0;              // orders pushed (engine thread only; async mode)
  std::atomic<std::uint64_t> sent_total_{0};    // orders the sender has handled (async mode)

  const bool inline_send_;                      // true -> send on the engine thread, no sender
  std::thread sender_thread_;                   // not started in inline mode
  std::atomic<bool> stop_{false};
  bool metrics_enabled_ = false;
  Metrics metrics_;
};

}  // namespace brindco
