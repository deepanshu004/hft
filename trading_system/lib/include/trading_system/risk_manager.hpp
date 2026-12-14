#pragma once
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_set>

#include <shared/config/key_value_config.hpp>
#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/result.hpp>
#include <shared/types/timestamp.hpp>
#include <trading_system/order_types.hpp>

namespace brindco {

enum class RiskReject : std::uint8_t {
  Size,         // order quantity too large
  Notional,     // price * qty over cap
  Position,     // would breach net position limit
  PriceBand,    // price too far from the reference
  Rate,         // too many orders per second
  Restricted,   // instrument on the restricted list
  StaleInputs,  // no reference price -> fail closed
};

const char* to_string(RiskReject r);

struct RiskLimits {
  std::int64_t max_order_qty = 1000;
  std::int64_t max_order_notional_paise = 50'000'000;  // 5,00,000 INR per order
  std::int64_t max_position_qty = 5000;                // per-instrument net cap
  std::int64_t price_band_bps = 1000;                  // +/-10% from the reference
  std::int64_t max_orders_per_sec = 200;

  static RiskLimits from_config(const KeyValueConfig& c);
};

std::unordered_set<std::uint32_t> restricted_from_config(const KeyValueConfig& c);

// Pre-trade risk. Every order crosses this; it fails CLOSED (a missing reference price is a
// reject, not a pass). The limits live in configuration, not code. Order-rate is a rolling
// 1-second window of admitted orders.
class RiskManager {
 public:
  explicit RiskManager(RiskLimits limits, std::unordered_set<std::uint32_t> restricted = {})
      : limits_(limits), restricted_(std::move(restricted)) {}

  // Returns ok() if the order may proceed, or the reason it is rejected.
  Status<RiskReject> check(const OrderIntent& o, Qty current_position,
                           std::optional<Price> reference, Timestamp now);

  void add_restricted(InstrumentId id) { restricted_.insert(id.value); }
  const RiskLimits& limits() const { return limits_; }

 private:
  RiskLimits limits_;
  std::unordered_set<std::uint32_t> restricted_;
  std::deque<std::int64_t> recent_order_ns_;  // timestamps of admitted orders (1s window)
};

}  // namespace brindco
