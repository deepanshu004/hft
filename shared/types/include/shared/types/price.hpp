#pragma once
#include <compare>
#include <cstdint>

namespace brindco {

// Price stored as an integer number of paise (1 INR = 100 paise). Integer arithmetic
// only on the hot path — never floating point. Tick size is a property of the
// instrument, not of the price.
struct Price {
  std::int64_t paise{};

  constexpr Price() = default;
  constexpr explicit Price(std::int64_t p) : paise(p) {}

  // Convenience for tests / config only (rounds to nearest paise). Not for the hot path.
  static constexpr Price from_rupees(double r) {
    return Price{static_cast<std::int64_t>(r * 100.0 + (r < 0 ? -0.5 : 0.5))};
  }
  constexpr double to_rupees() const { return static_cast<double>(paise) / 100.0; }  // display only

  friend constexpr bool operator==(const Price&, const Price&) = default;
  friend constexpr std::strong_ordering operator<=>(const Price&, const Price&) = default;

  friend constexpr Price operator+(Price a, Price b) { return Price{a.paise + b.paise}; }
  friend constexpr Price operator-(Price a, Price b) { return Price{a.paise - b.paise}; }
};

}  // namespace brindco
