#include <trading_system/order_manager.hpp>

namespace brindco {

ClOrdId OrderManager::create(const OrderIntent& intent, Timestamp now) {
  const ClOrdId id{engine_prefix_ | next_counter_++};
  Order o{};
  o.clordid = id;
  o.intent = intent;
  o.state = OrderState::PendingNew;
  o.created_ts = now.ns;
  orders_.emplace(id.value, o);
  return id;
}

void OrderManager::create_with_id(ClOrdId id, const OrderIntent& intent, Timestamp now) {
  Order o{};
  o.clordid = id;
  o.intent = intent;
  o.state = OrderState::PendingNew;
  o.created_ts = now.ns;
  orders_[id.value] = o;
  const std::uint64_t ctr = id.value & kCounterMask;  // advance past the replayed counter
  if (ctr >= next_counter_) next_counter_ = ctr + 1;
}

bool OrderManager::mark_rejected(ClOrdId id, std::uint8_t reason) {
  const auto it = orders_.find(id.value);
  if (it == orders_.end()) return false;
  it->second.state = OrderState::Rejected;
  it->second.reject_reason = reason;
  return true;
}

bool OrderManager::mark_sent(ClOrdId id) {
  const auto it = orders_.find(id.value);
  if (it == orders_.end()) return false;
  if (it->second.state != OrderState::PendingNew) return false;
  it->second.state = OrderState::Sent;
  return true;
}

void OrderManager::apply_report(const proto::ReportMessage& r) {
  
  const auto it = orders_.find(r.clordid.value);
  
  if (it == orders_.end()) return;  // unknown order: ignore
  
  Order& o = it->second;
  
  switch (r.type) {
    
    case proto::ReportType::Ack:
      o.exch_order = r.exch_order;
      if (o.state == OrderState::Sent) o.state = OrderState::Working;
      break;

    case proto::ReportType::PartialFill:
      o.filled += r.fill_qty;
      o.state = OrderState::PartiallyFilled;
      break;

    case proto::ReportType::Fill:
      o.filled += r.fill_qty;
      o.state = (o.filled.value >= o.intent.qty.value) ? OrderState::Filled : OrderState::PartiallyFilled;
      break;

    case proto::ReportType::Canceled:
      o.state = OrderState::Canceled;
      break;
    
      case proto::ReportType::Reject:
      o.state = OrderState::Rejected;
      break;
  }
}

const Order* OrderManager::get(ClOrdId id) const {
  const auto it = orders_.find(id.value);
  return it == orders_.end() ? nullptr : &it->second;
}

std::vector<ClOrdId> OrderManager::open_orders() const {
  std::vector<ClOrdId> out;
  for (const auto& kv : orders_) {
    const OrderState s = kv.second.state;
    if (s == OrderState::Sent || s == OrderState::Working || s == OrderState::PartiallyFilled) {
      out.push_back(kv.second.clordid);
    }
  }
  return out;
}

std::vector<ClOrdId> OrderManager::all_ids() const {
  std::vector<ClOrdId> out;
  out.reserve(orders_.size());
  for (const auto& kv : orders_) out.push_back(kv.second.clordid);
  return out;
}

std::size_t OrderManager::count(OrderState s) const {
  std::size_t n = 0;
  for (const auto& kv : orders_) {
    if (kv.second.state == s) ++n;
  }
  return n;
}

}  // namespace brindco
