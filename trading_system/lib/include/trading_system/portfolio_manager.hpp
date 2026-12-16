#pragma once
#include <cstdint>
#include <unordered_map>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

namespace brindco {

// Tracks net position and cash flow per instrument from fills, and marks P&L. Feeds the
// risk manager's position check and the end-of-day report.
class PortfolioManager {
 public:
  void on_fill(InstrumentId inst, Side side, Price price, Qty qty);

  Qty position(InstrumentId inst) const;
  std::int64_t cash_paise(InstrumentId inst) const;                 // signed cash from trades
  std::int64_t mark_to_market(InstrumentId inst, Price mark) const;  // cash + net * mark
  std::int64_t total_cash_paise() const;

 private:
  struct Pos {
    std::int64_t net = 0;   // net position (signed)
    std::int64_t cash = 0;  // paise received (+) / paid (-)
  };
  
  std::unordered_map<std::uint32_t, Pos> pos_;
};

}  // namespace brindco
