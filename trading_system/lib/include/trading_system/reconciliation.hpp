#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <shared/types/ids.hpp>
#include <shared/types/quantity.hpp>

namespace brindco {

struct PositionBreak {
  InstrumentId instrument{};
  Qty engine{};
  Qty exchange{};
};

// End-of-day reconciliation: compare the engine's net position per instrument against the
// exchange's record and flag every instrument where they disagree (a missing side counts as 0).
class Reconciliation {
 public:
  static std::vector<PositionBreak> compare(
      const std::unordered_map<std::uint32_t, std::int64_t>& engine,
      const std::unordered_map<std::uint32_t, std::int64_t>& exchange);
};

}  // namespace brindco
