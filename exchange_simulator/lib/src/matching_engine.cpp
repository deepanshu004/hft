#include <exchange_simulator/matching_engine.hpp>

namespace brindco::sim {

void MatchingEngine::apply_md(const proto::MdMessage& m) {
  RestingBook& bk = books_[m.instrument.value];
  switch (m.type) {
    case proto::MdType::Add:
      bk.add(m.book_order, m.side, m.price, m.qty);
      break;
    case proto::MdType::Modify:
      bk.modify(m.book_order, m.qty);
      break;
    case proto::MdType::Cancel:
      bk.cancel(m.book_order);
      break;
    case proto::MdType::Trade:
      bk.reduce(m.book_order, m.qty);
      break;
  }
}

std::vector<proto::ReportMessage> MatchingEngine::submit(const proto::OrderMessage& order) {
  switch (order.type) {
    case proto::OrdMsgType::New:
      return on_new(order);
    case proto::OrdMsgType::Cancel:
      return on_cancel(order);
  }
  return {};
}

std::vector<proto::ReportMessage> MatchingEngine::on_new(const proto::OrderMessage& o) {
  std::vector<proto::ReportMessage> reports;
  RestingBook& bk = books_[o.instrument.value];
  const OrderId exch{next_exch_order_++};

  proto::ReportMessage ack{};
  ack.clordid = o.clordid;
  ack.exch_order = exch;
  ack.type = proto::ReportType::Ack;
  ack.exec_id = next_exec_id_++;
  reports.push_back(ack);

  std::vector<Fill> fills;
  const Qty rem = bk.match(o.side, o.price, o.qty, fills);

  for (std::size_t i = 0; i < fills.size(); ++i) {
    const bool last = (i + 1 == fills.size());
    const bool complete = last && rem.value == 0;
    proto::ReportMessage r{};
    r.clordid = o.clordid;
    r.exch_order = exch;
    r.type = complete ? proto::ReportType::Fill : proto::ReportType::PartialFill;
    r.fill_price = fills[i].price;
    r.fill_qty = fills[i].qty;
    r.exec_id = next_exec_id_++;
    reports.push_back(r);
  }

  // Any unfilled remainder rests as a passive order so it can later fill, be traded, or cancel.
  if (rem.value > 0) {
    bk.add(exch, o.side, o.price, rem);
    by_clordid_[o.clordid.value] = OrderRef{o.instrument, exch};
  }
  return reports;
}

std::vector<proto::ReportMessage> MatchingEngine::on_cancel(const proto::OrderMessage& o) {
  std::vector<proto::ReportMessage> reports;
  proto::ReportMessage r{};
  r.clordid = o.clordid;

  const auto it = by_clordid_.find(o.clordid.value);
  if (it == by_clordid_.end()) {
    r.type = proto::ReportType::Reject;  // unknown order
    r.exec_id = next_exec_id_++;
    reports.push_back(r);
    return reports;
  }

  RestingBook& bk = books_[it->second.instrument.value];
  r.exch_order = it->second.exch_order;
  r.type = bk.cancel(it->second.exch_order) ? proto::ReportType::Canceled
                                            : proto::ReportType::Reject;  // already filled/gone
  r.exec_id = next_exec_id_++;
  by_clordid_.erase(it);
  reports.push_back(r);
  return reports;
}

std::size_t MatchingEngine::live_order_count() const {
  std::size_t n = 0;
  for (const auto& kv : books_) n += kv.second.live_orders();
  return n;
}

}  // namespace brindco::sim
