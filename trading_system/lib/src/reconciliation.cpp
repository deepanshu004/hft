#include <trading_system/reconciliation.hpp>

#include <unordered_set>

namespace brindco {

std::vector<PositionBreak> Reconciliation::compare(
    const std::unordered_map<std::uint32_t, std::int64_t>& engine,
    const std::unordered_map<std::uint32_t, std::int64_t>& exchange
) {
  std::vector<PositionBreak> breaks;

  std::unordered_set<std::uint32_t> keys;
  
  for (const auto& kv : engine) keys.insert(kv.first);
  for (const auto& kv : exchange) keys.insert(kv.first);

  for (const auto k : keys) {
    const auto e = engine.find(k);
    const auto x = exchange.find(k);
    const std::int64_t ev = (e == engine.end()) ? 0 : e->second;
    const std::int64_t xv = (x == exchange.end()) ? 0 : x->second;
    if (ev != xv) {
      breaks.push_back(PositionBreak{InstrumentId{k}, Qty{ev}, Qty{xv}});
    }
  }
  return breaks;
}

std::vector<ExchangeOrder> OrderReconciliation::missing_at_exchange(
    const std::unordered_set<std::uint64_t>& known,
    const std::vector<ExchangeOrder>& exchange_open) {
  std::vector<ExchangeOrder> missing;
  for (const auto& xo : exchange_open) {
    if (known.find(xo.clordid.value) == known.end()) missing.push_back(xo);
  }
  return missing;
}

std::vector<ClOrdId> OrderReconciliation::unknown_at_exchange(
    const std::vector<ClOrdId>& engine_open, const std::vector<ExchangeOrder>& exchange_open) {
  std::unordered_set<std::uint64_t> at_exchange;
  for (const auto& xo : exchange_open) at_exchange.insert(xo.clordid.value);
  std::vector<ClOrdId> unknown;
  for (const ClOrdId id : engine_open) {
    if (at_exchange.find(id.value) == at_exchange.end()) unknown.push_back(id);
  }
  return unknown;
}

}  // namespace brindco
