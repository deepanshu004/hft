#pragma once
#include <compare>
#include <cstdint>

namespace brindco {

// A span of time in nanoseconds.
struct Duration {
  std::int64_t ns{};

  constexpr Duration() = default;
  constexpr explicit Duration(std::int64_t n) : ns(n) {}

  static constexpr Duration nanos(std::int64_t n) { return Duration{n}; }
  static constexpr Duration micros(std::int64_t u) { return Duration{u * 1'000}; }
  static constexpr Duration millis(std::int64_t m) { return Duration{m * 1'000'000}; }
  static constexpr Duration seconds(std::int64_t s) { return Duration{s * 1'000'000'000}; }

  friend constexpr bool operator==(const Duration&, const Duration&) = default;
  friend constexpr std::strong_ordering operator<=>(const Duration&, const Duration&) = default;

  friend constexpr Duration operator+(Duration a, Duration b) { return Duration{a.ns + b.ns}; }
  friend constexpr Duration operator-(Duration a, Duration b) { return Duration{a.ns - b.ns}; }
};

// A point in time, in nanoseconds since an (unspecified) epoch. Use a monotonic clock
// for latency measurement and a wall clock for audit — the engine takes a Clock, so the
// epoch is whatever that clock defines.
struct Timestamp {
  std::int64_t ns{};

  constexpr Timestamp() = default;
  constexpr explicit Timestamp(std::int64_t n) : ns(n) {}

  friend constexpr bool operator==(const Timestamp&, const Timestamp&) = default;
  friend constexpr std::strong_ordering operator<=>(const Timestamp&, const Timestamp&) = default;

  friend constexpr Timestamp operator+(Timestamp t, Duration d) { return Timestamp{t.ns + d.ns}; }
  friend constexpr Duration operator-(Timestamp a, Timestamp b) { return Duration{a.ns - b.ns}; }
};

}  // namespace brindco
