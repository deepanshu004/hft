#include <trading_system/order_gateway.hpp>

namespace brindco {

bool OrderGateway::submit(const Order& o, ExchangeLink& link) {
  if (sent_.find(o.clordid.value) != sent_.end()) return false;  // already sent (idempotent)

  proto::OrderMessage m{};
  m.clordid = o.clordid;
  m.type = proto::OrdMsgType::New;
  m.instrument = o.intent.instrument;
  m.side = o.intent.side;
  m.price = o.intent.price;
  m.qty = o.intent.qty;

  link.send(m);
  sent_.insert(o.clordid.value);
  return true;
}

bool OrderGateway::cancel(const Order& o, ExchangeLink& link) {
  proto::OrderMessage m{};
  m.clordid = o.clordid;
  m.type = proto::OrdMsgType::Cancel;
  m.instrument = o.intent.instrument;
  link.send(m);
  return true;
}

}  // namespace brindco
