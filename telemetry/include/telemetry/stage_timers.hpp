#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>

#include <telemetry/histogram.hpp>

namespace brindco {

// A real monotonic timestamp in nanoseconds, for latency measurement. This is wall-clock
// elapsed time and is deliberately independent of the engine's injected (logical/audit) Clock.
inline std::uint64_t mono_ns() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

// Per-stage latency histograms for the tick-to-trade path (5.5). Disabled by default so the
// production path pays nothing; the benchmark turns it on.
struct StageTimers {
  bool enabled = false;
  Histogram feed_decode;     // decode + sequence check (per tick)
  Histogram book_update;     // order-book apply (per tick)
  Histogram strategy;        // signal evaluation (per tick)
  Histogram risk;            // pre-trade risk check (per order leg)
  Histogram journal_write;   // durable write-ahead OrderSent (per order leg)
  Histogram order_send;      // gateway submit over the link (per order leg)
  Histogram tick_to_trade;   // tick received -> both legs sent (per order-producing tick) [L1]
  Histogram tick_to_decision; // tick received -> decision published to the ring (per tick) [L2]

  void reserve(std::size_t n) {
    feed_decode = Histogram(n);
    book_update = Histogram(n);
    strategy = Histogram(n);
    risk = Histogram(n);
    journal_write = Histogram(n);
    order_send = Histogram(n);
    tick_to_trade = Histogram(n);
    tick_to_decision = Histogram(n);
  }
};

}  // namespace brindco
