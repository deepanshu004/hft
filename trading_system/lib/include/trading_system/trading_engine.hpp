#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <journal/journal.hpp>
#include <pipeline/spsc_ring.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/time/clock.hpp>
#include <shared/types/ids.hpp>
#include <telemetry/stage_timers.hpp>
#include <trading_system/engine_event.hpp>
#include <trading_system/kill_switch.hpp>
#include <trading_system/market_data_handler.hpp>
#include <trading_system/order_book.hpp>
#include <trading_system/order_gateway.hpp>
#include <trading_system/order_manager.hpp>
#include <trading_system/order_types.hpp>
#include <trading_system/portfolio_manager.hpp>
#include <trading_system/ports/exchange_link.hpp>
#include <trading_system/ports/recovery_link.hpp>
#include <trading_system/reconciliation.hpp>
#include <trading_system/recovery_manager.hpp>
#include <trading_system/risk_manager.hpp>
#include <trading_system/strategy_engine.hpp>

namespace brindco {

class AsyncOutputPipeline;  // L2 async output path (defined in async_output_pipeline.hpp)
class MmapOutputPipeline;   // L3 mmap journal + send-immediately path (mmap_output_pipeline.hpp)

struct EngineConfig {
  InstrumentId stock{1};
  InstrumentId future{2};
  StrategyConfig strategy{};
  RiskLimits risk_limits{};
  std::unordered_set<std::uint32_t> restricted{}; // Empty Set for storing the Instrument
  std::uint16_t engine_id = 0;  // high bits of every ClOrdId this engine mints (0 => legacy ids)
  // Safety circuit breaker: after this many CONSECUTIVE rate-limit rejections with no admitted
  // order in between, auto-arm the kill switch — a runaway strategy flooding past the rate limit
  // halts the desk. 0 disables it (the default), so existing behaviour is unchanged. There is no
  // auto-disarm: an operator must investigate and re-arm.
  std::uint32_t kill_on_consecutive_rate_rejects = 0;
};

// The orchestrator and single writer. It owns all engine state and is the only mutator; the
// pipeline market_data_handler -> order_book -> strategy -> OMS(create) -> risk -> kill ->
// gateway runs here, and every state change is journaled. Exactly-once is anchored by a
// durable OrderSent written before the gateway sends. deliver_report() is how adapters hand
// execution reports back; they never mutate state directly.
class TradingEngine {
 public:
  TradingEngine(EngineConfig cfg, ExchangeLink& link, Journal& journal, Clock& clock);

  void on_market_data(const proto::MdMessage& m);     // hot path (also pumps reports)
  void deliver_report(const proto::ReportMessage& r);  // adapter -> inbound queue
  void pump();                                         // process queued reports

  void arm_kill();     // block new orders + cancel open ones
  void disarm_kill();
  bool kill_armed() const { return kill_.armed(); }

  void recover_from(const std::string& journal_path);       // rebuild from an L1/L2 (write) log
  void recover_from_mmap(const std::string& journal_path);  // rebuild from an L3 (mmap) log

  // Market-data gap recovery (opt-in, driver-independent). Attach the reliable recovery channel —
  // TCP 2 in Driver 2, an in-process stream in Driver 1 — and the engine, on a MarketDataHandler
  // gap, requests the missing range through it, backfills the book, and only resumes trading once
  // the feed is whole again. Not attached (the default) => a gap leaves the feed out-of-sync and
  // the strategy is suppressed (fail-safe), matching the historical behaviour for callers with no
  // recovery wiring. Set before the first tick.
  void set_recovery_link(RecoveryLink* r) { recovery_link_ = r; }
  bool feed_in_sync() const { return out_of_sync_channels_.empty(); }
  std::uint64_t gaps_detected() const { return gaps_detected_; }
  std::uint64_t md_recovered() const { return md_recovered_; }
  std::uint32_t consecutive_rate_rejects() const { return consecutive_rate_rejects_; }  // runaway breaker
  std::uint64_t md_expected_seq(ChannelId ch) const { return mdh_.expected_seq(ch); }

  // Step 2 of recovery: reconcile replayed state against the exchange's live orders (an Order Mass
  // Status response). Any exchange order we do not know — matched by ClOrdId — is re-adopted into
  // state (recreated Sent/Working, counted in-flight, marked already-sent so it is never resent),
  // closing the L3 power-loss window. Returns how many orders were re-adopted. Call after a
  // recover_from*() and before resuming trading.
  std::size_t reconcile_with_exchange(const std::vector<ExchangeOrder>& exchange_open);

  // L2: run the output path (durability + network send) through an async pipeline instead of
  // blocking the engine thread on wait_durable()+submit(). Opt-in — when a pipeline is attached
  // the engine journals every event through it and publishes admitted orders to it; business
  // state stays single-writer here. Not attached (the default) => the synchronous L1 path, so
  // every existing caller and test keeps identical behaviour. Must be set before the first tick.
  void set_output_pipeline(AsyncOutputPipeline* p) { out_pipeline_ = p; }

  // L3: run the output path through the mmap journal + send-immediately pipeline. Like L2 this is
  // opt-in and mutually exclusive with it (attach at most one). The engine's decision logic and
  // in-flight reservations are shared with L2; only the sink differs. Weaker durability contract
  // than L1/L2 (page-cache-before-send, not fsync-before-send) — see mmap_output_pipeline.hpp.
  void set_mmap_pipeline(MmapOutputPipeline* p) { l3_ = p; }

  bool pipelined() const { return out_pipeline_ != nullptr || l3_ != nullptr; }
  std::int64_t reserved_qty(InstrumentId id) const;  // signed in-flight reservation (L2/L3), tests

  // Latency instrumentation (5.5). Off by default — the production path pays only a bool check.
  void enable_latency_timing(bool on) {
    timers_.enabled = on;
    if (on) timers_.reserve(1u << 20);
  }
  StageTimers& stage_timers() { return timers_; }

  // Accessors for tests / reporting.
  const OrderManager& oms() const { return oms_; }
  const PortfolioManager& portfolio() const { return portfolio_; }
  const RecoveryManager& recovery() const { return recovery_; }
  const OrderGateway& gateway() const { return gateway_; }
  OrderBook& book(InstrumentId id) { return books_[id.value]; }

 private:
  void on_signal(const Signal& sig);          // L1 synchronous output path
  void on_signal_pipelined(const Signal& sig);  // L2 async output path
  void recover_gap(ChannelId channel, std::uint64_t from, std::uint64_t to);  // backfill a MD gap
  void note_risk_reject(RiskReject reason);  // runaway circuit breaker: may auto-arm the kill switch
  void on_exec_report(const proto::ReportMessage& r);
  std::optional<Price> mid_of(InstrumentId id);
  EngineEvent order_event(EventType t, ClOrdId id, const OrderIntent& in, Timestamp now) const;
  std::uint64_t journal_event(const EngineEvent& ev);  // append-only; returns durability seq
  void apply_event(const EngineEvent& ev);             // replay path

  // L2 helpers. publish_* route an event through the async pipeline (journal-only, or carrying
  // an order the sender transmits once durable). The reservation bookkeeping keeps in-flight
  // (sent-but-unfilled) quantity counted against the position limit while the engine races
  // ahead of fills — so pipelining cannot over-trade a limit the synchronous path respected.
  void publish_journal_only(const EngineEvent& ev);
  void publish_order(const EngineEvent& ev, const proto::OrderMessage& order,
                     std::uint64_t tick_arrival_ns);
  std::int64_t position_with_reservation(InstrumentId id) const;
  void reserve_inflight(ClOrdId id, InstrumentId inst, Side side, Qty qty);
  void release_on_fill(ClOrdId id, InstrumentId inst, Side side, Qty fill_qty);
  void release_inflight(ClOrdId id, InstrumentId inst);

  EngineConfig cfg_;
  ExchangeLink& link_;
  Journal& journal_;
  Clock& clock_;

  MarketDataHandler mdh_;
  std::unordered_map<std::uint32_t, OrderBook> books_;
  StrategyEngine strategy_;
  RiskManager risk_;
  PortfolioManager portfolio_;
  OrderManager oms_;
  KillSwitch kill_;
  OrderGateway gateway_;
  RecoveryManager recovery_;

  // Inbound execution reports, handed from the ingress/sender thread to the engine thread
  // through a preallocated lock-free SPSC ring (no mutex, no per-report allocation). The thread
  // that calls deliver_report() is the single producer and touches only the ring; pump(), on the
  // engine thread, is the single consumer and is the only one that mutates engine state. In the
  // synchronous L1 path producer and consumer are the same thread, which the ring also supports.
  static constexpr std::size_t kReportRingCapacity = 2048;  // >> reports buffered between pumps
  pipeline::SpscRing<proto::ReportMessage, kReportRingCapacity> report_q_;
  std::unordered_set<std::uint64_t> seen_exec_;  // de-dup execution reports by ExecID
  std::uint64_t event_seq_ = 0;

  AsyncOutputPipeline* out_pipeline_ = nullptr;  // L2: attached => async output path (opt-in)
  MmapOutputPipeline* l3_ = nullptr;             // L3: attached => mmap + send-immediately (opt-in)
  std::unordered_map<std::uint32_t, std::int64_t> reserved_;     // instrument -> signed in-flight qty
  std::unordered_map<std::uint64_t, std::int64_t> order_reserved_;  // clordid -> its contribution
  std::uint64_t md_count_ = 0;   // applied market-data messages (for throttled on_market_data logs)
  std::uint64_t sig_count_ = 0;  // strategy signals fired (for throttled logging)

  // Market-data recovery (opt-in). The MarketDataHandler is the single owner of sequence/gap/
  // duplicate detection; the engine orchestrates recovery through this port and gates the strategy
  // on an open gap so it never trades a book it knows is incomplete.
  RecoveryLink* recovery_link_ = nullptr;
  std::unordered_set<std::uint16_t> out_of_sync_channels_;  // channels with an unhealed gap
  std::uint64_t gaps_detected_ = 0;   // MarketDataHandler gaps observed
  std::uint64_t md_recovered_ = 0;    // market-data messages backfilled via the recovery link
  std::uint32_t consecutive_rate_rejects_ = 0;  // runaway circuit breaker (see EngineConfig)

  StageTimers timers_;
  std::uint64_t tick_start_ns_ = 0;  // tick-received timestamp, for tick-to-trade
};

}  // namespace brindco
