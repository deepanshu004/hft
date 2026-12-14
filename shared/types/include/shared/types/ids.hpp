#pragma once
#include <compare>
#include <cstdint>

namespace brindco {

// Strongly-typed identifier: prevents mixing an OrderId with an InstrumentId etc.
// Zero-overhead over the underlying integer.
template <class Tag, class T = std::uint64_t>
struct StrongId {
  T value{};

  constexpr StrongId() = default;
  constexpr explicit StrongId(T v) : value(v) {}

  friend constexpr bool operator==(const StrongId&, const StrongId&) = default;
  friend constexpr std::strong_ordering operator<=>(const StrongId&, const StrongId&) = default;
};

using InstrumentId = StrongId<struct InstrumentIdTag, std::uint32_t>;
using OrderId      = StrongId<struct OrderIdTag>;      // exchange-side order id
using ClOrdId      = StrongId<struct ClOrdIdTag>;      // our idempotency key (monotonic)
using SeqNum       = StrongId<struct SeqNumTag>;       // market-data sequence number
using ChannelId    = StrongId<struct ChannelIdTag, std::uint16_t>;

}  // namespace brindco
