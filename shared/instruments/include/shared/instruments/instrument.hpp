#pragma once
#include <cstdint>
#include <string>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>

namespace brindco {

enum class InstrumentKind : std::uint8_t { CashEquity, StockFuture };

// Instrument conventions both the exchange and the engine MUST agree on, or fills will
// not reconcile. This is why instruments live in the shared contract layer.
struct Instrument {
  InstrumentId id{};
  std::string symbol;                  // e.g. "RELIANCE" or "RELIANCE-FUT"
  InstrumentKind kind{InstrumentKind::CashEquity};
  Price tick_size{Price{5}};           // minimum price increment (paise); NSE often 5p
  Qty lot_size{Qty{1}};                // cash lot 1; future lot = contract multiplier
  InstrumentId underlying{};           // for a future: the cash leg it tracks
};

}  // namespace brindco
