// Smoke test: proves the foundation compiles and the core value types behave.
#include <array>
#include <cstddef>
#include <span>

#include <shared/codec/codec.hpp>
#include <shared/instruments/instrument.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/testing/check.hpp>
#include <shared/time/clock.hpp>
#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/result.hpp>
#include <shared/types/side.hpp>
#include <shared/types/timestamp.hpp>
#include <telemetry/histogram.hpp>

using namespace brindco;

int main() {
  // --- strong ids ---
  const OrderId a{1};
  const OrderId b{2};
  CHECK(a != b);
  CHECK(a < b);

  // --- price / qty (integer, no float on the path) ---
  const Price p = Price::from_rupees(100.05);
  CHECK(p.paise == 10005);
  CHECK((Qty{50} + Qty{25}).value == 75);

  // --- side ---
  CHECK(opposite(Side::Buy) == Side::Sell);

  // --- deterministic clock ---
  SimClock clk{Timestamp{0}};
  clk.advance(Duration::micros(5));
  CHECK(clk.now().ns == 5000);

  // --- Result / Status ---
  const Result<int, int> good = 42;
  CHECK(good.has_value());
  CHECK(good.value() == 42);
  const Result<int, int> bad = err(7);
  CHECK(!bad.has_value());
  CHECK(bad.error() == 7);

  // --- instrument conventions ---
  Instrument inst;
  inst.symbol = "RELIANCE";
  inst.kind = InstrumentKind::CashEquity;
  CHECK(inst.tick_size.paise == 5);

  // --- codec round-trip (trivial, same-arch) ---
  proto::OrderMessage om{};
  om.clordid = ClOrdId{99};
  om.type = proto::OrdMsgType::New;
  om.side = Side::Buy;
  om.price = Price{10000};
  om.qty = Qty{10};
  std::array<std::byte, 128> buf{};
  const std::size_t n = codec::encode(om, buf);
  const auto back = codec::decode<proto::OrderMessage>(std::span<const std::byte>(buf.data(), n));
  CHECK(back.clordid == om.clordid);
  CHECK(back.price == om.price);
  CHECK(back.qty == om.qty);

  // --- telemetry ---
  Histogram h;
  for (std::uint64_t i = 1; i <= 100; ++i) h.record(i);
  CHECK(h.count() == 100);
  CHECK(h.max() == 100);
  CHECK(h.p50() >= 49 && h.p50() <= 51);

  RETURN_TEST_RESULT();
}
