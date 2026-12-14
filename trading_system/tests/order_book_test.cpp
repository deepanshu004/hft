#include <cstdint>

#include <shared/testing/check.hpp>
#include <trading_system/order_book.hpp>

using namespace brindco;

namespace {
proto::MdMessage md(proto::MdType t, Side s, std::uint64_t oid, std::int64_t px,
                    std::int64_t qty) {
  proto::MdMessage m{};
  m.channel = ChannelId{1};
  m.instrument = InstrumentId{1};
  m.type = t;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  m.qty = Qty{qty};
  return m;
}
}  // namespace

int main() {
  OrderBook b;

  b.apply(md(proto::MdType::Add, Side::Buy, 1, 10000, 10));
  b.apply(md(proto::MdType::Add, Side::Buy, 2, 9995, 5));
  b.apply(md(proto::MdType::Add, Side::Sell, 3, 10010, 7));
  CHECK(b.best_bid().value() == Price{10000});
  CHECK(b.best_ask().value() == Price{10010});
  CHECK(b.live_orders() == 3);
  CHECK(b.depth(Side::Buy) == 2);
  CHECK(b.verify());

  // Modify sets a new quantity.
  b.apply(md(proto::MdType::Modify, Side::Buy, 1, 10000, 20));
  CHECK(b.qty_at(Side::Buy, Price{10000}) == Qty{20});

  // Trade reduces the referenced resting order.
  b.apply(md(proto::MdType::Trade, Side::Sell, 3, 10010, 3));
  CHECK(b.qty_at(Side::Sell, Price{10010}) == Qty{4});

  // Trade consuming the remainder removes the order.
  b.apply(md(proto::MdType::Trade, Side::Sell, 3, 10010, 4));
  CHECK(!b.best_ask().has_value());

  // Cancel removes an order and its now-empty level.
  b.apply(md(proto::MdType::Cancel, Side::Buy, 2, 9995, 5));
  CHECK(b.depth(Side::Buy) == 1);
  CHECK(b.live_orders() == 1);
  CHECK(b.verify());

  // Operations on an unknown id are tolerated as no-ops.
  b.apply(md(proto::MdType::Cancel, Side::Buy, 999, 1, 1));
  b.apply(md(proto::MdType::Trade, Side::Sell, 999, 1, 1));
  b.apply(md(proto::MdType::Modify, Side::Buy, 999, 1, 1));
  CHECK(b.live_orders() == 1);
  CHECK(b.verify());

  RETURN_TEST_RESULT();
}
