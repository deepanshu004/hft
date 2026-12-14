#include <cstdint>
#include <vector>

#include <exchange_simulator/matching_engine.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;
using namespace brindco::sim;

namespace {
proto::OrderMessage new_order(std::uint64_t clid, InstrumentId inst, Side s, std::int64_t px,
                              std::int64_t qty) {
  proto::OrderMessage o{};
  o.clordid = ClOrdId{clid};
  o.type = proto::OrdMsgType::New;
  o.instrument = inst;
  o.side = s;
  o.price = Price{px};
  o.qty = Qty{qty};
  return o;
}
proto::OrderMessage cancel_order(std::uint64_t clid) {
  proto::OrderMessage o{};
  o.clordid = ClOrdId{clid};
  o.type = proto::OrdMsgType::Cancel;
  return o;
}
proto::MdMessage md(InstrumentId inst, proto::MdType t, Side s, std::uint64_t oid, std::int64_t px,
                    std::int64_t qty = 0) {
  proto::MdMessage m{};
  m.instrument = inst;
  m.type = t;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  m.qty = Qty{qty};
  return m;
}
}  // namespace

int main() {
  MatchingEngine me;
  const InstrumentId inst{1};

  // Passive sells rest (Ack only).
  const auto r1 = me.submit(new_order(1, inst, Side::Sell, 10010, 10));
  CHECK(r1.size() == 1);
  CHECK(r1[0].type == proto::ReportType::Ack);
  CHECK(me.book(inst).best_ask().value() == Price{10010});

  const auto r2 = me.submit(new_order(2, inst, Side::Sell, 10015, 5));
  CHECK(r2.size() == 1);

  // Aggressive buy crosses both ask levels and fully fills.
  const auto r3 = me.submit(new_order(3, inst, Side::Buy, 10015, 12));  // 10@10010 + 2@10015
  CHECK(r3.size() == 3);
  CHECK(r3[0].type == proto::ReportType::Ack);
  CHECK(r3[1].type == proto::ReportType::PartialFill);
  CHECK(r3[1].fill_qty == Qty{10});
  CHECK(r3[1].fill_price == Price{10010});
  CHECK(r3[2].type == proto::ReportType::Fill);
  CHECK(r3[2].fill_qty == Qty{2});
  CHECK(me.book(inst).qty_at(Side::Sell, Price{10015}) == Qty{3});

  // Aggressive buy partially fills; remainder rests as a bid.
  const auto r4 = me.submit(new_order(4, inst, Side::Buy, 10015, 10));  // 3@10015, 7 rests
  CHECK(r4.size() == 2);
  CHECK(r4[0].type == proto::ReportType::Ack);
  CHECK(r4[1].type == proto::ReportType::PartialFill);
  CHECK(r4[1].fill_qty == Qty{3});
  CHECK(me.book(inst).best_bid().value() == Price{10015});
  CHECK(me.book(inst).qty_at(Side::Buy, Price{10015}) == Qty{7});

  // Cancel the resting bid.
  const auto r5 = me.submit(cancel_order(4));
  CHECK(r5.size() == 1);
  CHECK(r5[0].type == proto::ReportType::Canceled);
  CHECK(!me.book(inst).best_bid().has_value());

  // Cancel an unknown order -> Reject.
  const auto r6 = me.submit(cancel_order(999));
  CHECK(r6.size() == 1);
  CHECK(r6[0].type == proto::ReportType::Reject);

  // Cancel an already-filled order -> Reject (cancel too late).
  const auto r7 = me.submit(cancel_order(3));
  CHECK(r7.size() == 1);
  CHECK(r7[0].type == proto::ReportType::Reject);

  // Every report carries a unique, increasing ExecID.
  CHECK(r1[0].exec_id != 0);
  CHECK(r3[0].exec_id < r3[1].exec_id);
  CHECK(r3[1].exec_id < r3[2].exec_id);

  // Market-data ingestion mirrors the market on the exchange's own book.
  MatchingEngine mkt;
  const InstrumentId sym{5};
  mkt.apply_md(md(sym, proto::MdType::Add, Side::Sell, 1, 10010, 10));
  mkt.apply_md(md(sym, proto::MdType::Add, Side::Buy, 2, 10000, 8));
  CHECK(mkt.book(sym).best_ask().value() == Price{10010});
  CHECK(mkt.book(sym).best_bid().value() == Price{10000});
  mkt.apply_md(md(sym, proto::MdType::Trade, Side::Sell, 1, 10010, 4));  // reduce order 1 to 6
  CHECK(mkt.book(sym).qty_at(Side::Sell, Price{10010}) == Qty{6});
  mkt.apply_md(md(sym, proto::MdType::Cancel, Side::Buy, 2, 10000));
  CHECK(!mkt.book(sym).best_bid().has_value());
  // An engine order now matches against that market liquidity (disjoint id ranges).
  const auto mr = mkt.submit(new_order(100, sym, Side::Buy, 10010, 6));
  CHECK(mr.back().type == proto::ReportType::Fill);
  CHECK(!mkt.book(sym).best_ask().has_value());

  RETURN_TEST_RESULT();
}
