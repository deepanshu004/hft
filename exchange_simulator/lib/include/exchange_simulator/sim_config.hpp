#pragma once
#include <cstddef>
#include <cstdint>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>

namespace brindco::sim {

// The "standard stream" specification from the brief (Part B, The data). A fixed seed
// regenerates the identical stream. All prices are in paise.
struct StreamSpec {
  std::uint64_t seed = 20261210ULL;  // brief's date; override for other streams

  // Volume & pacing: 1M messages over 30s — 5s burst at 100k/s, then 25s at 20k/s.
  std::size_t total_messages = 1'000'000;
  std::size_t burst_messages = 500'000;
  std::int64_t burst_interval_ns = 10'000;   // 100,000 msg/s
  std::int64_t steady_interval_ns = 50'000;  // 20,000 msg/s

  // Message mix (add/cancel/modify/trade). Trade is the remainder to 100.
  int pct_add = 45;
  int pct_cancel = 30;
  int pct_modify = 20;

  // Required book depth and arbitrage opportunities (ground truth).
  std::size_t depth_target = 1000;
  std::size_t opportunity_target = 1000;
  std::size_t opportunity_margin = 200;  // aim a little above target

  // Instruments: a cash equity and its near-month future, on one market-data channel.
  InstrumentId stock{1};
  InstrumentId future{2};
  ChannelId channel{1};

  // Pricing.
  Price stock_mid = Price::from_rupees(2500.00);  // ~a large-cap stock
  Price tick = Price{5};                           // 5 paise
  Price fair_basis = Price::from_rupees(5.00);     // future fair = stock + 5.00
  Price arb_threshold = Price{50};                 // 0.50: edge needed to count an opportunity
  Price disloc_margin = Price{25};                 // dislocate this far beyond the threshold

  // Add-price spread (in ticks) around the mid: wide in the burst to build deep book.
  std::size_t burst_price_span = 1200;
  std::size_t steady_price_span = 40;
  std::size_t max_order_qty = 100;

  std::size_t steady_messages() const { return total_messages - burst_messages; }
};

}  // namespace brindco::sim
