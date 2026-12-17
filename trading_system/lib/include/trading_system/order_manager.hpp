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

// The OMS. Owns order identity (the ClOrdId idempotency key) and the lifecycle state machine.
// Orders are created BEFORE risk runs, so a reject is still a recorded order. apply_report()
// folds execution reports back in, matched by ClOrdId.
//
// ClOrdIds are DETERMINISTIC: the engine_id in the high 16 bits, a per-engine monotonic counter
// in the low 48. One order is therefore globally identifiable and reproducible — replay restores
// the counter from the journal, and two engines with distinct ids can never mint the same key, so
// after a restart every live order at the exchange can be matched back by ClOrdId (the anchor the
// L3 recovery path relies on). engine_id 0 reproduces the historical 1,2,3,... numbering exactly.
class OrderManager {
 public:
  static constexpr unsigned kCounterBits = 48;
  static constexpr std::uint64_t kCounterMask = (std::uint64_t{1} << kCounterBits) - 1;

  explicit OrderManager(std::uint16_t engine_id = 0, std::uint64_t first_counter = 1)
      : engine_prefix_(static_cast<std::uint64_t>(engine_id) << kCounterBits),
        next_counter_(first_counter) {}

  ClOrdId create(const OrderIntent& intent, Timestamp now);  // -> PendingNew
  // Recreate an order with an explicit id during journal replay; advances the id counter.
  void create_with_id(ClOrdId id, const OrderIntent& intent, Timestamp now);
  bool mark_rejected(ClOrdId id, std::uint8_t reason);       // risk reject (terminal)
  bool mark_sent(ClOrdId id);                                // PendingNew -> Sent
  void apply_report(const proto::ReportMessage& r);          // Ack/Fill/Canceled/Reject

  const Order* get(ClOrdId id) const;
  std::vector<ClOrdId> open_orders() const;                  // Sent / Working / PartiallyFilled
  std::vector<ClOrdId> all_ids() const;                      // every order the OMS knows (recovery)
  std::size_t count(OrderState s) const;
  std::uint64_t peek_next_clordid() const { return engine_prefix_ | next_counter_; }

 private:
  std::unordered_map<std::uint64_t, Order> orders_;
  std::uint64_t engine_prefix_;  // engine_id << kCounterBits
  std::uint64_t next_counter_;   // low-48 monotonic counter
};

}  // namespace brindco
