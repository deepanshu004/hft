#include <shared/testing/check.hpp>
#include <trading_system/order_manager.hpp>

using namespace brindco;

namespace {
proto::ReportMessage report(ClOrdId id, proto::ReportType t, std::int64_t fill_qty = 0,
                            std::uint64_t exch = 0) {
  proto::ReportMessage r{};
  r.clordid = id;
  r.type = t;
  r.fill_qty = Qty{fill_qty};
  r.exch_order = OrderId{exch};
  return r;
}
}  // namespace

int main() {
  OrderManager om;  // engine_id 0 => legacy 1,2,3,... numbering
  const InstrumentId inst{1};

  // ClOrdId is minted monotonically; orders start PendingNew.
  const ClOrdId a = om.create(OrderIntent{inst, Side::Buy, Price{250000}, Qty{10}}, Timestamp{100});
  const ClOrdId b = om.create(OrderIntent{inst, Side::Sell, Price{250100}, Qty{5}}, Timestamp{101});
  CHECK(a == ClOrdId{1});
  CHECK(b == ClOrdId{2});
  CHECK(om.get(a)->state == OrderState::PendingNew);
  CHECK(om.count(OrderState::PendingNew) == 2);

  // Risk rejects b.
  CHECK(om.mark_rejected(b, 3));
  CHECK(om.get(b)->state == OrderState::Rejected);

  // a: sent -> acked (Working) -> partial -> full fill (Filled).
  CHECK(om.mark_sent(a));
  CHECK(om.get(a)->state == OrderState::Sent);
  CHECK(!om.mark_sent(a));  // can't re-send from Sent

  om.apply_report(report(a, proto::ReportType::Ack, 0, 555));
  CHECK(om.get(a)->state == OrderState::Working);
  CHECK(om.get(a)->exch_order == OrderId{555});

  om.apply_report(report(a, proto::ReportType::PartialFill, 4));
  CHECK(om.get(a)->state == OrderState::PartiallyFilled);
  CHECK(om.get(a)->filled == Qty{4});

  om.apply_report(report(a, proto::ReportType::Fill, 6));
  CHECK(om.get(a)->state == OrderState::Filled);
  CHECK(om.get(a)->filled == Qty{10});

  // Nothing open now (a Filled, b Rejected).
  CHECK(om.open_orders().empty());

  // A working order can be canceled.
  const ClOrdId c = om.create(OrderIntent{inst, Side::Buy, Price{249000}, Qty{3}}, Timestamp{200});
  CHECK(c == ClOrdId{3});
  om.mark_sent(c);
  om.apply_report(report(c, proto::ReportType::Ack));
  CHECK(om.open_orders().size() == 1);
  om.apply_report(report(c, proto::ReportType::Canceled));
  CHECK(om.get(c)->state == OrderState::Canceled);
  CHECK(om.open_orders().empty());

  // Reports for an unknown order are ignored (no crash).
  om.apply_report(report(ClOrdId{999}, proto::ReportType::Ack));

  // Deterministic ClOrdIds: a nonzero engine_id goes in the high 16 bits, the counter in the low
  // 48, so two engines never collide and an id decodes back to (engine_id, counter).
  OrderManager om7(7);
  const ClOrdId e = om7.create(OrderIntent{inst, Side::Buy, Price{1}, Qty{1}}, Timestamp{0});
  CHECK(e.value == ((std::uint64_t{7} << OrderManager::kCounterBits) | 1));
  CHECK((e.value >> OrderManager::kCounterBits) == 7);
  CHECK((e.value & OrderManager::kCounterMask) == 1);

  RETURN_TEST_RESULT();
}
