#pragma once
#include <cstdint>

namespace brindco {

// The event-sourcing record. These are the firm's own state changes (order lifecycle, risk,
// kill, limits) written to the journal; the order book is NOT journaled (it is market data,
// rebuilt from the feed/snapshot on recovery). Replaying these rebuilds the OMS, positions,
// kill state and the in-flight set — "rebuild from the log alone".
enum class EventType : std::uint16_t {
  OrderCreated = 1,
  OrderRiskRejected,
  OrderSent,  // the write-ahead, durable-before-send anchor for exactly-once
  OrderAcked,
  OrderFilled,  // one per partial or full fill
  OrderCanceled,
  OrderRejectedByExchange,
  KillActivated,
  KillDeactivated,
  LimitChanged,
};

// One flat, trivially-copyable record covering every event's fields (over-wide but simple to
// serialize by memcpy). Side: 0 = Buy, 1 = Sell.
struct EngineEvent {
  EventType type{};
  std::uint8_t side = 0;
  std::uint8_t reason = 0;
  std::uint32_t instrument = 0;
  std::uint64_t clordid = 0;
  std::uint64_t exch_order = 0;
  std::int64_t price = 0;
  std::int64_t qty = 0;
  std::int64_t ts = 0;
};

}  // namespace brindco
