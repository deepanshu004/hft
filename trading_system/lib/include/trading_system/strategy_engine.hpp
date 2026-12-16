#pragma once
#include <array>
#include <cstdint>
#include <optional>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>
#include <trading_system/order_book.hpp>

namespace brindco {

struct StrategyConfig {
  InstrumentId stock{1};
  InstrumentId future{2};
  Price fair_basis{500};       // future fair = stock + 5.00
  Price entry_threshold{50};   // Buy/Sell only if the difference is 0.50 paise
  Qty trade_qty{10}; // Max Buy/Sell for Stock/Future Quantity(10 Units)
};

struct SignalLeg {
  InstrumentId instrument{};
  Side side{};
  Price price{};
  Qty qty{};
};

struct Signal {
  std::array<SignalLeg, 2> legs{};
  int direction = 0;            // +1 future rich, -1 future cheap
  std::int64_t edge_paise = 0;
};

// A deliberately simple cash-futures arbitrage. Fires once per opportunity (on the rising
// edge): when the executable edge beyond fair value crosses the entry threshold, it emits
// both legs priced to cross the spread for immediate execution. Holding state (in_opportunity_)
// debounces so one opportunity yields one attempt — matching how the simulator counts them.
class StrategyEngine {
 public:
  explicit StrategyEngine(StrategyConfig cfg) : cfg_(cfg) {}

  std::optional<Signal> evaluate(const OrderBook& stock, const OrderBook& future);

  const StrategyConfig& config() const { return cfg_; }

 private:
  StrategyConfig cfg_;
  bool in_opportunity_ = false;
};

}  // namespace brindco
