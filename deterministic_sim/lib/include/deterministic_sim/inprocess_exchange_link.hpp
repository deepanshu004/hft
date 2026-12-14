#pragma once
#include <exchange_simulator/matching_engine.hpp>
#include <shared/protocol/messages.hpp>
#include <trading_system/ports/exchange_link.hpp>
#include <trading_system/trading_engine.hpp>

namespace brindco::driver {

// Driver 1 adapter: implements the engine's ExchangeLink by calling the in-process matching
// engine and handing the resulting execution reports straight back to the engine's inbound
// queue (deliver_report). No sockets — this is the deterministic path.
class InProcessExchangeLink : public ExchangeLink {
 public:
  explicit InProcessExchangeLink(sim::MatchingEngine& me) : me_(me) {}

  void set_engine(TradingEngine* e) { eng_ = e; }

  void send(const proto::OrderMessage& order) override {
    const auto reports = me_.submit(order);
    for (const auto& r : reports) {
      if (eng_) eng_->deliver_report(r);
    }
  }

 private:
  sim::MatchingEngine& me_;
  TradingEngine* eng_ = nullptr;
};

}  // namespace brindco::driver
