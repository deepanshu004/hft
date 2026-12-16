#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <journal/journal.hpp>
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
#include <trading_system/recovery_manager.hpp>
#include <trading_system/risk_manager.hpp>
#include <trading_system/strategy_engine.hpp>

namespace brindco {

struct EngineConfig {
  InstrumentId stock{1};
  InstrumentId future{2};
  StrategyConfig strategy{};
  RiskLimits risk_limits{};
  std::unordered_set<std::uint32_t> restricted{}; // Empty Set for storing the Instrument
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

  void recover_from(const std::string& journal_path);  // rebuild projections from the log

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
  void on_signal(const Signal& sig);
  void on_exec_report(const proto::ReportMessage& r);
  std::optional<Price> mid_of(InstrumentId id);
  EngineEvent order_event(EventType t, ClOrdId id, const OrderIntent& in, Timestamp now) const;
  std::uint64_t journal_event(const EngineEvent& ev);  // append-only; returns durability seq
  void apply_event(const EngineEvent& ev);             // replay path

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

  std::deque<proto::ReportMessage> report_q_;
  std::unordered_set<std::uint64_t> seen_exec_;  // de-dup execution reports by ExecID
  std::uint64_t event_seq_ = 0;

  StageTimers timers_;
  std::uint64_t tick_start_ns_ = 0;  // tick-received timestamp, for tick-to-trade
};

}  // namespace brindco
