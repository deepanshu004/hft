#include <trading_system/risk_manager.hpp>

#include <sstream>
#include <string>

namespace brindco
{

  const char *to_string(RiskReject r)
  {
    switch (r)
    {
    case RiskReject::Size:
      return "Size";
    case RiskReject::Notional:
      return "Notional";
    case RiskReject::Position:
      return "Position";
    case RiskReject::PriceBand:
      return "PriceBand";
    case RiskReject::Rate:
      return "Rate";
    case RiskReject::Restricted:
      return "Restricted";
    case RiskReject::StaleInputs:
      return "StaleInputs";
    }
    return "?";
  }

  RiskLimits RiskLimits::from_config(const KeyValueConfig &c)
  {
    RiskLimits l;
    l.max_order_qty = c.get_i64("max_order_qty", l.max_order_qty);
    l.max_order_notional_paise = c.get_i64("max_order_notional_paise", l.max_order_notional_paise);
    l.max_position_qty = c.get_i64("max_position_qty", l.max_position_qty);
    l.price_band_bps = c.get_i64("price_band_bps", l.price_band_bps);
    l.max_orders_per_sec = c.get_i64("max_orders_per_sec", l.max_orders_per_sec);
    return l;
  }

  std::unordered_set<std::uint32_t> restricted_from_config(const KeyValueConfig &c)
  {
    std::unordered_set<std::uint32_t> out;
    const std::string list = c.get_string("restricted_instruments", "");
    std::stringstream ss(list);
    std::string tok;
    while (std::getline(ss, tok, ','))
    {
      const auto b = tok.find_first_not_of(" \t");
      if (b == std::string::npos)
        continue;
      const auto e = tok.find_last_not_of(" \t");
      const std::string t = tok.substr(b, e - b + 1);
      try
      {
        out.insert(static_cast<std::uint32_t>(std::stoul(t)));
      }
      catch (...)
      {
        // ignore malformed entries
      }
    }
    return out;
  }

  Status<RiskReject> RiskManager::check(const OrderIntent &o, Qty current_position,
                                        std::optional<Price> reference, Timestamp now)
  {
    // Restricted list.
    if (restricted_.find(o.instrument.value) != restricted_.end())
      return err(RiskReject::Restricted);

    // Order size.
    if (o.qty.value <= 0 || o.qty.value > limits_.max_order_qty)
      return err(RiskReject::Size);

    // Notional.
    const std::int64_t notional = o.price.paise * o.qty.value;
    if (notional > limits_.max_order_notional_paise)
      return err(RiskReject::Notional);

    // Price band — fail CLOSED when the reference is missing/stale.
    if (!reference)
      return err(RiskReject::StaleInputs);
    const std::int64_t ref = reference->paise;
    const std::int64_t band = ref * limits_.price_band_bps / 10000;
    if (o.price.paise < ref - band || o.price.paise > ref + band)
      return err(RiskReject::PriceBand);

    // Net position.
    const std::int64_t signed_qty = (o.side == Side::Buy) ? o.qty.value : -o.qty.value;
    const std::int64_t new_pos = current_position.value + signed_qty;
    if (new_pos > limits_.max_position_qty || new_pos < -limits_.max_position_qty)
    {
      return err(RiskReject::Position);
    }

    // Order rate — rolling 1-second window of admitted orders.
    constexpr std::int64_t kWindowNs = 1'000'000'000;
    while (!recent_order_ns_.empty() && recent_order_ns_.front() <= now.ns - kWindowNs)
    {
      recent_order_ns_.pop_front();
    }
    if (static_cast<std::int64_t>(recent_order_ns_.size()) >= limits_.max_orders_per_sec)
    {
      return err(RiskReject::Rate);
    }
    recent_order_ns_.push_back(now.ns);

    return ok();
  }

} // namespace brindco
