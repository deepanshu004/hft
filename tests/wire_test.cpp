#include <cstddef>
#include <vector>

#include <shared/protocol/wire.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;

int main() {
  std::vector<std::byte> buf;

  proto::MdMessage md{};
  md.seq = SeqNum{7};
  md.instrument = InstrumentId{1};
  md.type = proto::MdType::Add;
  md.side = Side::Buy;
  md.book_order = OrderId{42};
  md.price = Price{10000};
  md.qty = Qty{5};

  proto::OrderMessage ord{};
  ord.clordid = ClOrdId{99};
  ord.type = proto::OrdMsgType::New;
  ord.price = Price{20000};
  ord.qty = Qty{3};

  wire::append_frame(buf, wire::Type::MarketData, md);
  wire::append_frame(buf, wire::Type::Order, ord);
  wire::append_control(buf, wire::Type::EndOfStream);

  // Feed the bytes in two awkward splits to exercise partial-frame handling.
  wire::FrameParser parser;
  const std::size_t mid = buf.size() / 3;
  parser.feed(buf.data(), mid);
  parser.feed(buf.data() + mid, buf.size() - mid);

  const auto f1 = parser.next();
  CHECK(f1.has_value());
  CHECK(f1->type == wire::Type::MarketData);
  const auto md2 = wire::read_payload<proto::MdMessage>(f1->payload.data(), f1->payload.size());
  CHECK(md2.seq == SeqNum{7});
  CHECK(md2.book_order == OrderId{42});
  CHECK(md2.price == Price{10000});

  const auto f2 = parser.next();
  CHECK(f2.has_value());
  CHECK(f2->type == wire::Type::Order);
  const auto ord2 = wire::read_payload<proto::OrderMessage>(f2->payload.data(), f2->payload.size());
  CHECK(ord2.clordid == ClOrdId{99});
  CHECK(ord2.qty == Qty{3});

  const auto f3 = parser.next();
  CHECK(f3.has_value());
  CHECK(f3->type == wire::Type::EndOfStream);
  CHECK(f3->payload.empty());

  // Nothing left.
  CHECK(!parser.next().has_value());

  RETURN_TEST_RESULT();
}
