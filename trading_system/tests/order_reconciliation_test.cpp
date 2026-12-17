// Order-level recovery reconciliation (the pure matching rules). missing_at_exchange finds live
// venue orders our replayed state does not know (the L3 lost-send window); unknown_at_exchange
// finds the reverse (we think it is live, the venue does not report it) for operator attention.
#include <unordered_set>
#include <vector>

#include <shared/testing/check.hpp>
#include <trading_system/reconciliation.hpp>

using namespace brindco;

namespace {
ExchangeOrder xo(std::uint64_t id) {
  ExchangeOrder o{};
  o.clordid = ClOrdId{id};
  o.instrument = InstrumentId{1};
  o.side = Side::Buy;
  o.price = Price{100};
  o.qty = Qty{10};
  return o;
}
}  // namespace

int main() {
  // Journal replay rebuilt orders {1,2,3}. The venue reports {2,3,99,100} live.
  const std::unordered_set<std::uint64_t> known = {1, 2, 3};
  const std::vector<ExchangeOrder> venue = {xo(2), xo(3), xo(99), xo(100)};

  const auto missing = OrderReconciliation::missing_at_exchange(known, venue);
  CHECK(missing.size() == 2);  // 99 and 100 are unknown to us -> re-adopt
  std::unordered_set<std::uint64_t> got;
  for (const auto& o : missing) got.insert(o.clordid.value);
  CHECK(got.count(99) == 1);
  CHECK(got.count(100) == 1);
  CHECK(got.count(2) == 0);  // known, not missing

  // Nothing missing when the venue is a subset of what we know.
  CHECK(OrderReconciliation::missing_at_exchange(known, {xo(1), xo(2)}).empty());

  // We believe {1,2,3,55} are open; the venue reports {2,3,99}. 1 and 55 are unknown at the venue.
  const std::vector<ClOrdId> engine_open = {ClOrdId{1}, ClOrdId{2}, ClOrdId{3}, ClOrdId{55}};
  const std::vector<ExchangeOrder> venue2 = {xo(2), xo(3), xo(99)};
  const auto unknown = OrderReconciliation::unknown_at_exchange(engine_open, venue2);
  CHECK(unknown.size() == 2);
  std::unordered_set<std::uint64_t> un;
  for (const ClOrdId id : unknown) un.insert(id.value);
  CHECK(un.count(1) == 1);
  CHECK(un.count(55) == 1);
  CHECK(un.count(2) == 0);

  RETURN_TEST_RESULT();
}
