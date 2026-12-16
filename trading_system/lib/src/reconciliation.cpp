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

}  // namespace brindco
