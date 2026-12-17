#include <trading_system/strategy_engine.hpp>

namespace brindco
{

  std::optional<Signal> StrategyEngine::evaluate(const OrderBook &stock, const OrderBook &future)
  {

  // std::fprintf(stderr, "Strategy Engine Function Started");

    const auto sb = stock.best_bid();
    const auto sa = stock.best_ask();
    const auto fb = future.best_bid();
    const auto fa = future.best_ask();

    if (!(sb && sa && fb && fa))
    {
      in_opportunity_ = false;
      return std::nullopt;
    }

    const std::int64_t basis = cfg_.fair_basis.paise;
    const std::int64_t edge_a = fb->paise - sa->paise - basis; // sell future / buy stock
    const std::int64_t edge_b = sb->paise + basis - fa->paise; // sell stock / buy future

    std::int64_t edge;
    int dir;

    if (edge_a >= edge_b)
    {
      edge = edge_a;
      dir = +1;
    }
    else
    {
      edge = edge_b;
      dir = -1;
    }

    const bool above = edge > cfg_.entry_threshold.paise;

    if (above && !in_opportunity_)
    {
      in_opportunity_ = true;
      Signal s{};
      s.direction = dir;
      s.edge_paise = edge;
      if (dir > 0)
      { // future rich: sell the future at its bid, buy the stock at its ask
        s.legs[0] = SignalLeg{cfg_.future, Side::Sell, *fb, cfg_.trade_qty};
        s.legs[1] = SignalLeg{cfg_.stock, Side::Buy, *sa, cfg_.trade_qty};
      }
      else
      { // future cheap: buy the future at its ask, sell the stock at its bid
        s.legs[0] = SignalLeg{cfg_.future, Side::Buy, *fa, cfg_.trade_qty};
        s.legs[1] = SignalLeg{cfg_.stock, Side::Sell, *sb, cfg_.trade_qty};
      }
      return s;
    }

    if (!above)
      in_opportunity_ = false;

    return std::nullopt;
  }

} // namespace brindco
