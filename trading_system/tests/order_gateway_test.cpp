#include <vector>

#include <shared/testing/check.hpp>
#include <trading_system/order_gateway.hpp>
#include <trading_system/order_manager.hpp>
#include <trading_system/ports/exchange_link.hpp>

using namespace brindco;

namespace {
struct FakeLink : ExchangeLink {
  std::vector<proto::OrderMessage> sent;
  void send(const proto::OrderMessage& o) override { sent.push_back(o); }
};
Order mkorder(std::uint64_t clid, InstrumentId inst, Side s, std::int64_t px, std::int64_t qty) {
  Order o{};
  o.clordid = ClOrdId{clid};
  o.intent = OrderIntent{inst, s, Price{px}, Qty{qty}};
  return o;
}
}  // namespace

int main() {
  OrderGateway gw;
  FakeLink link;
  const InstrumentId inst{1};

  const Order o = mkorder(1, inst, Side::Buy, 250000, 5);
  CHECK(gw.submit(o, link));
  CHECK(link.sent.size() == 1);
  CHECK(link.sent[0].clordid == ClOrdId{1});
  CHECK(link.sent[0].type == proto::OrdMsgType::New);
  CHECK(link.sent[0].qty == Qty{5});
  CHECK(gw.was_sent(ClOrdId{1}));

  // Idempotent: a second submit of the same ClOrdId does not re-send.
  CHECK(!gw.submit(o, link));
  CHECK(link.sent.size() == 1);
  CHECK(gw.sent_count() == 1);

  // Cancel emits a Cancel message.
  CHECK(gw.cancel(o, link));
  CHECK(link.sent.size() == 2);
  CHECK(link.sent[1].type == proto::OrdMsgType::Cancel);

  // A recovery-seeded sent set blocks a resend after restart.
  OrderGateway gw2;
  gw2.mark_already_sent(ClOrdId{7});
  const Order o7 = mkorder(7, inst, Side::Sell, 250000, 1);
  CHECK(!gw2.submit(o7, link));

  RETURN_TEST_RESULT();
}
