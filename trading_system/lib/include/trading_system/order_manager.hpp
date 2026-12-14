#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>
#include <shared/types/timestamp.hpp>
#include <trading_system/order_types.hpp>

namespace brindco {

struct Order {
  ClOrdId clordid{};
  OrderIntent intent{};
  OrderState state = OrderState::PendingNew;
  Qty filled{0};
  OrderId exch_order{};       // assigned on Ack
  std::int64_t created_ts = 0;
  std::uint8_t reject_reason = 0;
};

// The OMS. Owns order identity (the ClOrdId idempotency key, minted monotonically) and the
// lifecycle state machine. Orders are created BEFORE risk runs, so a reject is still a
// recorded order. apply_report() folds execution reports back in, matched by ClOrdId.
class OrderManager {
 public:
  explicit OrderManager(std::uint64_t first_clordid = 1) : next_clordid_(first_clordid) {}

  ClOrdId create(const OrderIntent& intent, Timestamp now);  // -> PendingNew
  // Recreate an order with an explicit id during journal replay; advances the id counter.
  void create_with_id(ClOrdId id, const OrderIntent& intent, Timestamp now);
  bool mark_rejected(ClOrdId id, std::uint8_t reason);       // risk reject (terminal)
  bool mark_sent(ClOrdId id);                                // PendingNew -> Sent
  void apply_report(const proto::ReportMessage& r);          // Ack/Fill/Canceled/Reject

  const Order* get(ClOrdId id) const;
  std::vector<ClOrdId> open_orders() const;                  // Sent / Working / PartiallyFilled
  std::size_t count(OrderState s) const;
  std::uint64_t peek_next_clordid() const { return next_clordid_; }

 private:
  std::unordered_map<std::uint64_t, Order> orders_;
  std::uint64_t next_clordid_;
};

}  // namespace brindco
