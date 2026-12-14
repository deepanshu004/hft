#include <cstdio>
#include <fstream>
#include <optional>

#include <shared/config/key_value_config.hpp>
#include <shared/testing/check.hpp>
#include <trading_system/risk_manager.hpp>

using namespace brindco;

namespace {
OrderIntent oi(InstrumentId inst, Side s, std::int64_t px, std::int64_t qty) {
  return OrderIntent{inst, s, Price{px}, Qty{qty}};
}
}  // namespace

int main() {
  RiskLimits lim;
  lim.max_order_qty = 100;
  lim.max_order_notional_paise = 100'000'000;
  lim.max_position_qty = 500;
  lim.price_band_bps = 1000;  // +/-10%
  lim.max_orders_per_sec = 5;

  RiskManager rm(lim, {777});  // instrument 777 restricted
  const InstrumentId inst{1};
  const std::optional<Price> ref = Price{250000};
  const Timestamp t{0};

  // Clean order passes.
  CHECK(rm.check(oi(inst, Side::Buy, 250000, 10), Qty{0}, ref, t).has_value());

  // Each limit rejects with its reason.
  {
    const auto r = rm.check(oi(inst, Side::Buy, 250000, 101), Qty{0}, ref, t);
    CHECK(!r.has_value() && r.error() == RiskReject::Size);
  }
  {
    const auto r = rm.check(oi(inst, Side::Buy, 2'000'000, 100), Qty{0}, ref, t);  // 2e8 > 1e8
    CHECK(!r.has_value() && r.error() == RiskReject::Notional);
  }
  {
    const auto r = rm.check(oi(inst, Side::Buy, 300000, 10), Qty{0}, ref, t);  // > +10% band
    CHECK(!r.has_value() && r.error() == RiskReject::PriceBand);
  }
  {
    const auto r = rm.check(oi(inst, Side::Buy, 250000, 10), Qty{0}, std::nullopt, t);  // fail closed
    CHECK(!r.has_value() && r.error() == RiskReject::StaleInputs);
  }
  {
    const auto r = rm.check(oi(inst, Side::Buy, 250000, 10), Qty{495}, ref, t);  // 505 > 500
    CHECK(!r.has_value() && r.error() == RiskReject::Position);
  }
  {
    const auto r = rm.check(oi(InstrumentId{777}, Side::Buy, 250000, 10), Qty{0}, ref, t);
    CHECK(!r.has_value() && r.error() == RiskReject::Restricted);
  }

  // Order rate: 5 admitted in the window, the 6th is rejected; clears after 1s.
  RiskManager rm2(lim);
  const Timestamp t0{1'000'000'000};
  int admitted = 0;
  for (int i = 0; i < 5; ++i) {
    if (rm2.check(oi(inst, Side::Buy, 250000, 1), Qty{0}, ref, t0).has_value()) ++admitted;
  }
  CHECK(admitted == 5);
  {
    const auto r = rm2.check(oi(inst, Side::Buy, 250000, 1), Qty{0}, ref, t0);
    CHECK(!r.has_value() && r.error() == RiskReject::Rate);
  }
  const Timestamp t1{t0.ns + 1'000'000'001};
  CHECK(rm2.check(oi(inst, Side::Buy, 250000, 1), Qty{0}, ref, t1).has_value());

  // Limits load from a config file.
  {
    const char* path = "risk_test.conf";
    {
      std::ofstream f(path);
      f << "max_order_qty = 7\n";
      f << "restricted_instruments = 3, 4\n";
    }
    KeyValueConfig c;
    CHECK(c.load(path));
    const RiskLimits loaded = RiskLimits::from_config(c);
    CHECK(loaded.max_order_qty == 7);
    const auto restricted = restricted_from_config(c);
    CHECK(restricted.find(3) != restricted.end());
    CHECK(restricted.find(4) != restricted.end());
    std::remove(path);

    RiskManager rm3(loaded, restricted);
    {
      const auto r = rm3.check(oi(inst, Side::Buy, 250000, 8), Qty{0}, ref, Timestamp{0});
      CHECK(!r.has_value() && r.error() == RiskReject::Size);  // 8 > 7
    }
    {
      const auto r = rm3.check(oi(InstrumentId{3}, Side::Buy, 250000, 1), Qty{0}, ref, Timestamp{0});
      CHECK(!r.has_value() && r.error() == RiskReject::Restricted);
    }
  }

  RETURN_TEST_RESULT();
}
