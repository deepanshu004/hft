#pragma once
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

namespace brindco {

struct PositionBreak {
  InstrumentId instrument{};
  Qty engine{};
  Qty exchange{};
};

// End-of-day reconciliation: compare the engine's net position per instrument against the
// exchange's record and flag every instrument where they disagree (a missing side counts as 0).
class Reconciliation {
 public:
  static std::vector<PositionBreak> compare(
      const std::unordered_map<std::uint32_t, std::int64_t>& engine,
      const std::unordered_map<std::uint32_t, std::int64_t>& exchange);
};

// One live order as the exchange reports it — the payload of an "Order Mass Status Request"
// response (modeled on the existing proto::QueryMessage / TCP-2 recovery channel; this project
// has no FIX stack, so the FIX logon + ResendRequest wire protocol itself is out of scope and the
// status set is supplied by whatever adapter speaks to the venue).
struct ExchangeOrder {
  ClOrdId clordid{};
  OrderId exch_order{};
  InstrumentId instrument{};
  Side side{};
  Price price{};
  Qty qty{};
  Qty filled{};
};

// Order-level recovery reconciliation. L3's durability contract (page-cache before send, device
// sync async) admits a power-loss window: orders we actually sent whose OrderSent record never
// reached the device. On restart we replay the journal (the orders we *know*), then ask the venue
// for its live orders; any the venue has that our replayed state does not — matched by ClOrdId —
// is one of those lost sends and must be re-adopted, never re-sent. This is the backstop that
// makes the weaker durability safe. It also surfaces the reverse (orders we think are live but the
// venue never saw) for operator attention.
class OrderReconciliation {
 public:
  // Exchange orders whose ClOrdId is absent from `known` (the ids journal replay rebuilt).
  static std::vector<ExchangeOrder> missing_at_exchange(
      const std::unordered_set<std::uint64_t>& known,
      const std::vector<ExchangeOrder>& exchange_open);

  // ClOrdIds we believe are live but the exchange did not report (sent-locally, never-reached, or
  // already terminal at the venue) — a break for an operator to investigate, not auto-resolved.
  static std::vector<ClOrdId> unknown_at_exchange(
      const std::vector<ClOrdId>& engine_open,
      const std::vector<ExchangeOrder>& exchange_open);
};

}  // namespace brindco
