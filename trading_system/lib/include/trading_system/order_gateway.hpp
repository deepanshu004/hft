#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_set>

#include <shared/types/ids.hpp>
#include <trading_system/order_manager.hpp>
#include <trading_system/ports/exchange_link.hpp>

namespace brindco {

// Exactly-once submission. The engine journals OrderSent durably BEFORE calling submit(); the
// gateway additionally refuses to send the same ClOrdId twice, and recovery seeds the
// already-sent set from the journal — so replaying an intent or restarting never produces a
// second live order.
class OrderGateway {
 public:
  bool submit(const Order& o, ExchangeLink& link);  // false if this ClOrdId was already sent
  bool cancel(const Order& o, ExchangeLink& link);

  void mark_already_sent(ClOrdId id) { sent_.insert(id.value); }
  bool was_sent(ClOrdId id) const { return sent_.find(id.value) != sent_.end(); }
  std::size_t sent_count() const { return sent_.size(); }

 private:
  std::unordered_set<std::uint64_t> sent_;
};

}  // namespace brindco
