#include <vector>

#include <exchange_simulator/resting_book.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;
using namespace brindco::sim;

int main() {
  RestingBook b;
  CHECK(!b.best_bid().has_value());
  CHECK(!b.best_ask().has_value());

  // Build a small two-sided book.
  CHECK(b.add(OrderId{1}, Side::Buy, Price{10000}, Qty{10}));
  CHECK(b.add(OrderId{2}, Side::Buy, Price{9995}, Qty{5}));
  CHECK(b.add(OrderId{3}, Side::Sell, Price{10010}, Qty{7}));
  CHECK(b.add(OrderId{4}, Side::Sell, Price{10015}, Qty{3}));

  CHECK(b.best_bid().value() == Price{10000});
  CHECK(b.best_ask().value() == Price{10010});
  CHECK(b.depth(Side::Buy) == 2);
  CHECK(b.depth(Side::Sell) == 2);
  CHECK(b.live_orders() == 4);
  CHECK(b.verify());

  // Duplicate id is rejected.
  CHECK(!b.add(OrderId{1}, Side::Buy, Price{9990}, Qty{1}));

  // Modify quantity in place.
  CHECK(b.modify(OrderId{1}, Qty{20}));
  CHECK(b.qty_at(Side::Buy, Price{10000}) == Qty{20});

  // Cancel removes the order (and the now-empty level).
  CHECK(b.cancel(OrderId{2}));
  CHECK(b.depth(Side::Buy) == 1);
  CHECK(!b.cancel(OrderId{999}));
  CHECK(b.verify());

  // --- matching ---
  // Aggressive buy of 5 crosses the best ask (10010, qty 7) -> one fill of 5.
  std::vector<Fill> fills;
  Qty rem = b.match(Side::Buy, Price{10010}, Qty{5}, fills);
  CHECK(rem == Qty{0});
  CHECK(fills.size() == 1);
  CHECK(fills[0].qty == Qty{5});
  CHECK(fills[0].price == Price{10010});
  CHECK(b.qty_at(Side::Sell, Price{10010}) == Qty{2});
  CHECK(b.verify());

  // Aggressive buy of 4 sweeps the rest of 10010 (2) then 2 @ 10015.
  fills.clear();
  rem = b.match(Side::Buy, Price{10015}, Qty{4}, fills);
  CHECK(rem == Qty{0});
  CHECK(fills.size() == 2);
  CHECK(b.best_ask().value() == Price{10015});
  CHECK(b.qty_at(Side::Sell, Price{10015}) == Qty{1});
  CHECK(b.verify());

  // A limit below the best ask does not cross.
  fills.clear();
  rem = b.match(Side::Buy, Price{10000}, Qty{5}, fills);
  CHECK(rem == Qty{5});
  CHECK(fills.empty());
  CHECK(b.verify());

  // Aggressive sell crosses the bid side.
  fills.clear();
  rem = b.match(Side::Sell, Price{10000}, Qty{30}, fills);  // bid is 20 @ 10000
  CHECK(rem == Qty{10});                                     // 20 filled, 10 remains
  CHECK(fills.size() == 1);
  CHECK(fills[0].price == Price{10000});
  CHECK(!b.best_bid().has_value());                          // bid fully consumed
  CHECK(b.verify());

  RETURN_TEST_RESULT();
}
