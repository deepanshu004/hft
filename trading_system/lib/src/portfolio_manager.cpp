#include <trading_system/portfolio_manager.hpp>

namespace brindco {

void PortfolioManager::on_fill(InstrumentId inst, Side side, Price price, Qty qty) {
  Pos& p = pos_[inst.value];
  const std::int64_t q = qty.value;
  const std::int64_t px = price.paise;
  if (side == Side::Buy) {
    p.net += q;
    p.cash -= q * px;
  } else {
    p.net -= q;
    p.cash += q * px;
  }
}

Qty PortfolioManager::position(InstrumentId inst) const {
  const auto it = pos_.find(inst.value);
  return Qty{it == pos_.end() ? 0 : it->second.net};
}

std::int64_t PortfolioManager::cash_paise(InstrumentId inst) const {
  const auto it = pos_.find(inst.value);
  return it == pos_.end() ? 0 : it->second.cash;
}

std::int64_t PortfolioManager::mark_to_market(InstrumentId inst, Price mark) const {
  const auto it = pos_.find(inst.value);
  if (it == pos_.end()) return 0;
  return it->second.cash + it->second.net * mark.paise;
}

std::int64_t PortfolioManager::total_cash_paise() const {
  std::int64_t total = 0;
  for (const auto& kv : pos_) total += kv.second.cash;
  return total;
}

}  // namespace brindco
