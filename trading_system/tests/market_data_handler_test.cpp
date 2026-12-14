#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <shared/codec/codec.hpp>
#include <shared/testing/check.hpp>
#include <trading_system/market_data_handler.hpp>

using namespace brindco;

namespace {
proto::MdMessage md(std::uint64_t seq) {
  proto::MdMessage m{};
  m.channel = ChannelId{1};
  m.seq = SeqNum{seq};
  m.instrument = InstrumentId{1};
  m.type = proto::MdType::Add;
  m.side = Side::Buy;
  m.book_order = OrderId{seq};
  m.price = Price{10000};
  m.qty = Qty{1};
  return m;
}
}  // namespace

int main() {
  MarketDataHandler h;
  using S = MarketDataHandler::Status;

  // In order.
  CHECK(h.on_message(md(1)).status == S::Ok);
  CHECK(h.on_message(md(2)).status == S::Ok);
  CHECK(h.on_message(md(3)).status == S::Ok);
  CHECK(h.expected_seq(ChannelId{1}) == 4);

  // Gap: 4 and 5 missing, 6 arrives.
  const auto g = h.on_message(md(6));
  CHECK(g.status == S::Gap);
  CHECK(g.gap_from == 4);
  CHECK(g.gap_to == 5);
  CHECK(h.expected_seq(ChannelId{1}) == 7);

  // Old / duplicate sequences.
  CHECK(h.on_message(md(6)).status == S::Duplicate);
  CHECK(h.on_message(md(3)).status == S::Duplicate);

  // Back in order.
  CHECK(h.on_message(md(7)).status == S::Ok);

  // Resync after recovery jumps the expected sequence.
  h.resync(ChannelId{1}, 100);
  CHECK(h.on_message(md(100)).status == S::Ok);
  CHECK(h.expected_seq(ChannelId{1}) == 101);

  // Decode-from-bytes path.
  std::array<std::byte, 128> buf{};
  const std::size_t n = codec::encode(md(101), buf);
  const auto d = h.on_bytes(std::span<const std::byte>(buf.data(), n));
  CHECK(d.status == S::Ok);
  CHECK(d.msg.seq == SeqNum{101});

  RETURN_TEST_RESULT();
}
