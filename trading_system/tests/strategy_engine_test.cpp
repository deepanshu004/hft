#include <cstdint>

#include <shared/testing/check.hpp>
#include <trading_system/order_book.hpp>
#include <trading_system/strategy_engine.hpp>

using namespace brindco;

namespace {
proto::MdMessage add(InstrumentId inst, Side s, std::uint64_t oid, std::int64_t px,
                     std::int64_t qty) {
  proto::MdMessage m{};
  m.instrument = inst;
  m.type = proto::MdType::Add;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  m.qty = Qty{qty};
  return m;
}
proto::MdMessage cancel(InstrumentId inst, Side s, std::uint64_t oid, std::int64_t px) {
  proto::MdMessage m{};
  m.instrument = inst;
  m.type = proto::MdType::Cancel;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  return m;
}
}  // namespace

int main() {
  const InstrumentId stk{1};
  const InstrumentId fut{2};
  StrategyConfig cfg;  // fair_basis 500, threshold 50, qty 10
  StrategyEngine strat(cfg);

  OrderBook stock;
  OrderBook future;

  // Stock around 2500.00: bid 249995 / ask 250005.
  stock.apply(add(stk, Side::Buy, 1, 249995, 100));
  stock.apply(add(stk, Side::Sell, 2, 250005, 100));

  // Future at fair (~2505): bid 250495 / ask 250505 -> edges ~ -10, no signal.
  future.apply(add(fut, Side::Buy, 10, 250495, 50));
  future.apply(add(fut, Side::Sell, 11, 250505, 50));
  CHECK(!strat.evaluate(stock, future).has_value());

  // Dislocate future rich: bid 250600 / ask 250605.
  // edge_a = 250600 - 250005 - 500 = 95 > 50 -> fire, sell future / buy stock.
  future.apply(cancel(fut, Side::Buy, 10, 250495));
  future.apply(cancel(fut, Side::Sell, 11, 250505));
  future.apply(add(fut, Side::Buy, 12, 250600, 50));
  future.apply(add(fut, Side::Sell, 13, 250605, 50));

  const auto sig = strat.evaluate(stock, future);
  CHECK(sig.has_value());
  CHECK(sig->direction == +1);
  CHECK(sig->edge_paise == 95);
  CHECK(sig->legs[0].instrument == fut);
  CHECK(sig->legs[0].side == Side::Sell);
  CHECK(sig->legs[0].price == Price{250600});
  CHECK(sig->legs[1].instrument == stk);
  CHECK(sig->legs[1].side == Side::Buy);
  CHECK(sig->legs[1].price == Price{250005});
  CHECK(sig->legs[0].qty == Qty{10});

  // Same elevated state -> no re-fire (debounced).
  CHECK(!strat.evaluate(stock, future).has_value());

  // Opportunity closes (future back to fair) -> no signal, state resets.
  future.apply(cancel(fut, Side::Buy, 12, 250600));
  future.apply(cancel(fut, Side::Sell, 13, 250605));
  future.apply(add(fut, Side::Buy, 14, 250495, 50));
  future.apply(add(fut, Side::Sell, 15, 250505, 50));
  CHECK(!strat.evaluate(stock, future).has_value());

  // Dislocate future cheap: ask 250400 / bid 250395.
  // edge_b = 249995 + 500 - 250400 = 95 > 50 -> fire, buy future / sell stock.
  future.apply(cancel(fut, Side::Buy, 14, 250495));
  future.apply(cancel(fut, Side::Sell, 15, 250505));
  future.apply(add(fut, Side::Buy, 16, 250395, 50));
  future.apply(add(fut, Side::Sell, 17, 250400, 50));

  const auto sig2 = strat.evaluate(stock, future);
  CHECK(sig2.has_value());
  CHECK(sig2->direction == -1);
  CHECK(sig2->legs[0].instrument == fut);
  CHECK(sig2->legs[0].side == Side::Buy);
  CHECK(sig2->legs[0].price == Price{250400});
  CHECK(sig2->legs[1].instrument == stk);
  CHECK(sig2->legs[1].side == Side::Sell);
  CHECK(sig2->legs[1].price == Price{249995});

  RETURN_TEST_RESULT();
}
