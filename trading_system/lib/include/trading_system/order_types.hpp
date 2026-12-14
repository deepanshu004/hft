#pragma once
#include <cstdint>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

namespace brindco {

// A single-leg order the engine intends to place. Produced by the strategy (per leg) or the
// terminal, consumed by the OMS and risk.
struct OrderIntent {
  InstrumentId instrument{};
  Side side{};
  Price price{};
  Qty qty{};
};

// The lifecycle an order moves through (see docs/ARCHITECTURE.md §5). Created in the OMS
// before risk runs, so even a reject is a first-class, auditable object.
enum class OrderState : std::uint8_t {
  PendingNew,       // created in the OMS, awaiting risk
  Rejected,         // risk said no / kill-switch blocked (terminal)
  Sent,             // written-ahead and sent, awaiting ack (the in-flight state)
  Working,          // acknowledged by the exchange
  PartiallyFilled,
  Filled,           // terminal
  Canceled          // terminal
};

inline const char* to_string(OrderState s) {
  switch (s) {
    case OrderState::PendingNew:      return "PendingNew";
    case OrderState::Rejected:        return "Rejected";
    case OrderState::Sent:            return "Sent";
    case OrderState::Working:         return "Working";
    case OrderState::PartiallyFilled: return "PartiallyFilled";
    case OrderState::Filled:          return "Filled";
    case OrderState::Canceled:        return "Canceled";
  }
  return "?";
}

}  // namespace brindco
