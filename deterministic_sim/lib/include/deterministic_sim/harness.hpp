#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <deterministic_sim/inprocess_exchange_link.hpp>
#include <deterministic_sim/inprocess_recovery_link.hpp>
#include <exchange_simulator/matching_engine.hpp>
#include <exchange_simulator/stream_generator.hpp>
#include <journal/async_journal.hpp>
#include <journal/file_journal.hpp>
#include <journal/journal.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

namespace brindco::driver {

struct HarnessConfig {
  sim::StreamSpec stream{};
  EngineConfig engine{};
  std::string journal_path = "deterministic_sim.journal";
  double feed_drop_prob = 0.0;        // packet loss on the engine's market-data feed
  std::uint64_t feed_fault_seed = 1;
  bool measure_latency = false;       // enable per-stage tick-to-trade timing (5.5)
  bool async_journal = false;         // L1: group-commit background journal instead of sync fsync
};

struct RunResult {
  std::size_t messages = 0;
  std::size_t feed_drops = 0;
  std::size_t retransmitted = 0;  // messages recovered after a detected gap
  std::size_t orders_sent = 0;
  std::size_t opportunities = 0;  // ground truth
};

// Driver 1 — the authoritative, in-process, single-thread, seeded harness. It pre-generates
// the standard stream, publishes it to the exchange (ground-truth book) and to the engine
// (subject to feed faults), and heals dropped packets by retransmission (the TCP-2 role). The
// engine trades against the exchange's liquidity; time advances by the stream's own timestamps.
class Harness {
 public:
  explicit Harness(HarnessConfig cfg);

  RunResult run();

  TradingEngine& engine() { return *engine_; }
  sim::MatchingEngine& exchange() { return exchange_; }
  SimClock& clock() { return clock_; }
  const std::vector<sim::Opportunity>& opportunities() const { return opportunities_; }
  const std::vector<proto::MdMessage>& stream() const { return stream_; }

  // Reference books (pure market data, no engine trading) for consistency checks.
  const sim::RestingBook& reference_stock_book() const { return gen_.stock_book(); }
  const sim::RestingBook& reference_future_book() const { return gen_.future_book(); }

 private:
  void deliver(const proto::MdMessage& m);

  HarnessConfig cfg_;
  sim::StreamGenerator gen_;
  std::vector<proto::MdMessage> stream_;
  std::vector<sim::Opportunity> opportunities_;
  sim::MatchingEngine exchange_;
  SimClock clock_{Timestamp{0}};
  std::unique_ptr<Journal> journal_;
  std::unique_ptr<InProcessExchangeLink> link_;
  std::unique_ptr<InProcessRecoveryLink> recovery_;  // TCP-2 role: retransmit from the stored stream
  std::unique_ptr<TradingEngine> engine_;
};

}  // namespace brindco::driver
