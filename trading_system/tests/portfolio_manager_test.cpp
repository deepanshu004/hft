#include <shared/testing/check.hpp>
#include <trading_system/portfolio_manager.hpp>

using namespace brindco;

int main() {
  PortfolioManager pm;
  const InstrumentId stk{1};
  const InstrumentId fut{2};

  // Buy 10 @ 2500.00 -> long 10, paid 25,00,000 paise.
  pm.on_fill(stk, Side::Buy, Price{250000}, Qty{10});
  CHECK(pm.position(stk) == Qty{10});
  CHECK(pm.cash_paise(stk) == -2500000);

  // Sell 10 @ 2501.00 -> flat, received 25,01,000 -> net cash +1000 (1000 paise = 10.00).
  pm.on_fill(stk, Side::Sell, Price{250100}, Qty{10});
  CHECK(pm.position(stk) == Qty{0});
  CHECK(pm.cash_paise(stk) == 1000);

  // Flat position: mark-to-market equals realised cash regardless of mark.
  CHECK(pm.mark_to_market(stk, Price{999999}) == 1000);

  // Short the future: sell 5 @ 2505.00.
  pm.on_fill(fut, Side::Sell, Price{250500}, Qty{5});
  CHECK(pm.position(fut) == Qty{-5});
  CHECK(pm.cash_paise(fut) == 5 * 250500);

  // Mark the short at 2504.00 -> MTM = cash + net*mark = 1252500 + (-5*250400) = +5000.
  CHECK(pm.mark_to_market(fut, Price{250400}) == 5 * 250500 - 5 * 250400);

  // Instruments are independent; totals aggregate cash.
  CHECK(pm.total_cash_paise() == 1000 + 5 * 250500);

  RETURN_TEST_RESULT();
}
