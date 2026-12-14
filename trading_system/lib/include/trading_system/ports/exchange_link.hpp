#pragma once
#include <shared/protocol/messages.hpp>

namespace brindco {

// Port: the engine's outbound link to the exchange order-entry gateway. TCP 1 in Driver 2,
// an in-process call in Driver 1. The engine sends orders here; execution reports arrive back
// through TradingEngine::deliver_report(), fed by whichever adapter implements this port. The
// engine core depends only on this interface, never on the exchange simulator.
class ExchangeLink {
 public:
  virtual ~ExchangeLink() = default;
  virtual void send(const proto::OrderMessage& order) = 0;
};

}  // namespace brindco
