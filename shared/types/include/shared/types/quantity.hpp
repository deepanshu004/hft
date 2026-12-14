#pragma once
#include <compare>
#include <cstdint>

namespace brindco {

// Order / fill quantity, in shares (cash) or contracts (future). Integer only.
struct Qty {
  std::int64_t value{};

  constexpr Qty() = default;
  constexpr explicit Qty(std::int64_t v) : value(v) {}

  friend constexpr bool operator==(const Qty&, const Qty&) = default;
  friend constexpr std::strong_ordering operator<=>(const Qty&, const Qty&) = default;

  constexpr Qty& operator+=(Qty o) { value += o.value; return *this; }
  constexpr Qty& operator-=(Qty o) { value -= o.value; return *this; }

  friend constexpr Qty operator+(Qty a, Qty b) { return Qty{a.value + b.value}; }
  friend constexpr Qty operator-(Qty a, Qty b) { return Qty{a.value - b.value}; }
};

}  // namespace brindco
