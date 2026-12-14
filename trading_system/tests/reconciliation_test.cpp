#include <cstdint>
#include <unordered_map>

#include <shared/testing/check.hpp>
#include <trading_system/reconciliation.hpp>

using namespace brindco;

int main() {
  const std::unordered_map<std::uint32_t, std::int64_t> engine = {{1, 100}, {2, -50}, {3, 10}};
  const std::unordered_map<std::uint32_t, std::int64_t> exchange = {{1, 100}, {2, -40}, {4, 5}};

  // 1 matches; 2 differs; 3 engine-only; 4 exchange-only -> 3 breaks.
  const auto breaks = Reconciliation::compare(engine, exchange);
  CHECK(breaks.size() == 3);

  bool saw2 = false, saw3 = false, saw4 = false;
  for (const auto& b : breaks) {
    if (b.instrument == InstrumentId{2}) {
      saw2 = true;
      CHECK(b.engine == Qty{-50});
      CHECK(b.exchange == Qty{-40});
    }
    if (b.instrument == InstrumentId{3}) {
      saw3 = true;
      CHECK(b.engine == Qty{10});
      CHECK(b.exchange == Qty{0});
    }
    if (b.instrument == InstrumentId{4}) {
      saw4 = true;
      CHECK(b.engine == Qty{0});
      CHECK(b.exchange == Qty{5});
    }
  }
  CHECK(saw2 && saw3 && saw4);

  // Identical records -> no breaks.
  CHECK(Reconciliation::compare(engine, engine).empty());

  RETURN_TEST_RESULT();
}
