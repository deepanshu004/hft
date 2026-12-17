#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

#include <pipeline/multicast_ring.hpp>
#include <pipeline/sequence.hpp>
#include <shared/protocol/messages.hpp>
#include <telemetry/histogram.hpp>
#include <trading_system/engine_event.hpp>
#include <trading_system/ports/exchange_link.hpp>

namespace brindco {

// One unit of outbound work published by the engine (single producer) onto the multicast ring.
// Every command is journaled; a command with has_order also carries an order the Network Sender
// transmits — but only after this command is durable. Trivially copyable so the ring is a plain
// preallocated buffer with no per-entry allocation or construction.
struct OutboundCommand {
  std::uint64_t journal_seq = 0;      // the engine's own event sequence, written into the frame
  EngineEvent event{};                // the state change to persist (type, ts, order fields)
  bool has_order = false;             // true -> the sender transmits `order` once durable
  proto::OrderMessage order{};        // valid iff has_order
  std::uint64_t tick_arrival_ns = 0;  // mono_ns when the originating tick arrived (tick-to-wire)
  std::uint64_t enqueue_ns = 0;       // mono_ns when publish() ran (journal latency; set here)
};

// L2 — the LMAX-Disruptor-style async output pipeline.
//
// The engine thread calls publish() and returns immediately: it never fsyncs and never touches
// the network. Two dedicated consumers read the same ring:
//
//   Journal thread : drains all published commands, writes them, issues ONE fsync for the batch
//                    (adaptive group commit — the batch is however much has arrived), then
//                    advances the durability watermark (its own ring cursor).
//   Network Sender : transmits each order-bearing command, but only once the watermark has
//                    passed it (durable-before-send is enforced by the sender gating on the
//                    journal cursor — correct by construction, not by a second barrier).
//
// The producer is held back only if it would lap the slower consumer (backpressure); sized as
// it is, that effectively never happens in steady state. Business state (OMS/risk/portfolio)
// stays single-writer on the engine thread and is untouched here.
class AsyncOutputPipeline {
 public:
  struct Metrics {
    Histogram journal_latency;       // publish() -> durable, per command (ns)
    Histogram tick_to_wire;          // tick arrival -> link.send, per order (ns)
    std::uint64_t journaled = 0;     // commands made durable
    std::uint64_t sent = 0;          // orders transmitted
    std::uint64_t fsync_batches = 0; // group-commit fsyncs (fewer per order = better batching)
    std::uint64_t send_failures = 0; // transmissions the link rejected/threw on
    std::uint64_t backpressure = 0;  // publish() calls that had to wait for a free slot
  };

  AsyncOutputPipeline(std::string journal_path, ExchangeLink& link);
  ~AsyncOutputPipeline();

  AsyncOutputPipeline(const AsyncOutputPipeline&) = delete;
  AsyncOutputPipeline& operator=(const AsyncOutputPipeline&) = delete;

  // Producer (engine thread). Copies the command into the ring and publishes it; spins only if
  // the ring is full. Returns the ring sequence assigned (also its durability sequence).
  std::int64_t publish(const OutboundCommand& cmd);

  // Highest ring sequence whose journal record is fsynced to stable storage.
  std::int64_t durable_seq() const { return journal_cursor_.load(); }
  // Highest ring sequence the sender has transmitted (or skipped, for journal-only commands).
  std::int64_t sent_seq() const { return sender_cursor_.load(); }
  // Highest ring sequence published by the producer.
  std::int64_t published_seq() const { return ring_.cursor(); }

  // Block until every command published so far has been journaled AND handled by the sender.
  void drain();

  void enable_metrics(bool on, std::size_t reserve_n = 0);
  const Metrics& metrics() const { return metrics_; }

 private:
  void journal_run();
  void sender_run();

  static constexpr std::size_t kCapacity = 1u << 15;  // 32768 slots, preallocated

  pipeline::MulticastRing<OutboundCommand, kCapacity> ring_;
  pipeline::Sequence journal_cursor_;  // durability watermark (advanced after fsync)
  pipeline::Sequence sender_cursor_;   // sender progress
  std::int64_t produced_ = -1;         // producer's next-1 (engine thread only)

  int fd_ = -1;
  ExchangeLink& link_;

  std::atomic<bool> stop_{false};
  bool metrics_enabled_ = false;
  Metrics metrics_;

  std::thread journal_thread_;
  std::thread sender_thread_;
};

}  // namespace brindco
