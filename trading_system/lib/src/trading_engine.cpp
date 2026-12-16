#include <trading_system/trading_engine.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <utility>

#include <journal/file_journal.hpp>

namespace brindco {

namespace {
constexpr std::uint8_t kKillReason = 255;
std::uint8_t side_code(Side s) { return s == Side::Buy ? 0u : 1u; }
Side side_from_code(std::uint8_t c) { return c == 0 ? Side::Buy : Side::Sell; }
}  // namespace

TradingEngine::TradingEngine(EngineConfig cfg, ExchangeLink& link, Journal& journal, Clock& clock)
    : cfg_(std::move(cfg)),
      link_(link),
      journal_(journal),
      clock_(clock),
      strategy_(cfg_.strategy),
      risk_(cfg_.risk_limits, cfg_.restricted) {
  books_[cfg_.stock.value];   // ensure both books exist for strategy evaluation
  books_[cfg_.future.value];
}

void TradingEngine::on_market_data(const proto::MdMessage& m) {
  
  const bool timing = timers_.enabled;
  const std::uint64_t t0 = timing ? mono_ns() : 0;

  // MarketDataHandler::Decoded -> auto type
  // The function checks the message's sequence number and returns its status along with the message.
  // Not Necessary -> Already we computer and recovered. Later remove this
  const auto d = mdh_.on_message(m);

  if (d.status == MarketDataHandler::Status::Duplicate) return;  // drop stale/duplicate ticks
  
  const std::uint64_t t1 = timing ? mono_ns() : 0;

  // A gap is healed by retransmission at the driver level (Driver 1) / via TCP 2 (Driver 2);
  // here we apply what arrived.
  books_[m.instrument.value].apply(d.msg);

  const std::uint64_t t2 = timing ? mono_ns() : 0;

  const auto sig = strategy_.evaluate(books_[cfg_.stock.value], books_[cfg_.future.value]);
  const std::uint64_t t3 = timing ? mono_ns() : 0;

  if (timing) {
    timers_.feed_decode.record(t1 - t0);
    timers_.book_update.record(t2 - t1);
    timers_.strategy.record(t3 - t2);
  }

  if (sig) {
    tick_start_ns_ = t0;
    on_signal(*sig);
  }

  // This processes all pending execution reports stored in the engine's internal report queue.
  pump();
}

void TradingEngine::on_signal(const Signal& sig) {
  const Timestamp now = clock_.now();
  const bool timing = timers_.enabled;

  // Pass 1: create, risk-check, and append OrderSent for every leg that is admitted — but do
  // NOT send yet. We collect the legs to send and the highest durability seq across them.
  std::array<ClOrdId, 2> to_send{}; // [5001, 5002]; 
  std::size_t n_send = 0; // 2
  std::uint64_t barrier_seq = 0; // 102

  for (const auto& leg : sig.legs) {
    // Create a order intent
    const OrderIntent intent{leg.instrument, leg.side, leg.price, leg.qty};

    // store ordder in OMS
    const ClOrdId id = oms_.create(intent, now);

    // Store logs in Journal
    journal_event(order_event(EventType::OrderCreated, id, intent, now));

    // Risk Validation
    const auto ref = mid_of(leg.instrument);
    
    // 
    const Qty pos = portfolio_.position(leg.instrument);
    
    const std::uint64_t r0 = timing ? mono_ns() : 0;

    // Check the Risk of Order - Order Intent, Position, reference price and current time
    const auto verdict = risk_.check(intent, pos, ref, now);


    const std::uint64_t r1 = timing ? mono_ns() : 0;
    if (timing) timers_.risk.record(r1 - r0);

    // If Risk Manager Reject the Order
    if (!verdict) {
      const auto reason = static_cast<std::uint8_t>(verdict.error());
      oms_.mark_rejected(id, reason);
      EngineEvent ev = order_event(EventType::OrderRiskRejected, id, intent, now);
      ev.reason = reason;
      journal_event(ev);
      continue;
    }

    // Check the Kill Switch
    if (kill_.armed()) {
      oms_.mark_rejected(id, kKillReason);
      EngineEvent ev = order_event(EventType::OrderRiskRejected, id, intent, now);
      ev.reason = kKillReason;
      journal_event(ev);
      continue;
    }

    // If both check Passes - Means Order Approved and Kill Switch is OFF
    // Create a Event Object and give it to journal system to append this event and it return sequence no
    const std::uint64_t jseq = journal_event(order_event(EventType::OrderSent, id, intent, now));
    // Update order status - SENT in OMS
    oms_.mark_sent(id);
    // Tell recover module to add this order in sent list for tracking
    recovery_.note_sent(id);
    // Place order id in temporary array
    to_send[n_send++] = id;

    if (jseq > barrier_seq) barrier_seq = jseq;
  }

  // One durability barrier for the whole tick (group commit), THEN send every admitted leg.
  if (n_send > 0) { // n_send is approved order count
    const std::uint64_t j0 = timing ? mono_ns() : 0;
    journal_.wait_durable(barrier_seq);  // write-ahead: durable before any order leaves
    const std::uint64_t j1 = timing ? mono_ns() : 0;
    if (timing) timers_.journal_write.record(j1 - j0);

    // Send Order to Exchange
    for (std::size_t i = 0; i < n_send; ++i) {
      const std::uint64_t s0 = timing ? mono_ns() : 0;

      // Order sent to gateway
      if (const Order* o = oms_.get(to_send[i])) gateway_.submit(*o, link_);
      const std::uint64_t s1 = timing ? mono_ns() : 0;
      if (timing) timers_.order_send.record(s1 - s0);
    }
  }
  if (timing) timers_.tick_to_trade.record(mono_ns() - tick_start_ns_);
}

void TradingEngine::on_exec_report(const proto::ReportMessage& r) {
  // Idempotent under duplicate/out-of-order delivery: apply each ExecID at most once.
  if (r.exec_id != 0) {
    if (seen_exec_.find(r.exec_id) != seen_exec_.end()) return;
    seen_exec_.insert(r.exec_id);
  }

  oms_.apply_report(r);
  const Order* o = oms_.get(r.clordid);
  if (!o) return;

  EngineEvent ev{};

  ev.clordid = r.clordid.value;
  ev.instrument = o->intent.instrument.value;
  ev.side = side_code(o->intent.side);
  ev.ts = clock_.now().ns;

  switch (r.type) {
    case proto::ReportType::Ack:
      ev.type = EventType::OrderAcked;
      ev.exch_order = r.exch_order.value;
      recovery_.note_terminal(r.clordid);  // confirmed at the exchange
      journal_event(ev);
      break;

    case proto::ReportType::PartialFill:
    case proto::ReportType::Fill:
      portfolio_.on_fill(o->intent.instrument, o->intent.side, r.fill_price, r.fill_qty);
      ev.type = EventType::OrderFilled;
      ev.price = r.fill_price.paise;
      ev.qty = r.fill_qty.value;
      if (r.type == proto::ReportType::Fill) recovery_.note_terminal(r.clordid);
      journal_event(ev);
      break;
    case proto::ReportType::Canceled:
      ev.type = EventType::OrderCanceled;
      recovery_.note_terminal(r.clordid);
      journal_event(ev);
      break;
    case proto::ReportType::Reject:
      ev.type = EventType::OrderRejectedByExchange;
      recovery_.note_terminal(r.clordid);
      journal_event(ev);
      break;
  }
}

void TradingEngine::deliver_report(const proto::ReportMessage& r) { report_q_.push_back(r); }

void TradingEngine::pump() {
  while (!report_q_.empty()) {
    const proto::ReportMessage r = report_q_.front();
    report_q_.pop_front();
    on_exec_report(r);
  }
}

void TradingEngine::arm_kill() {
  kill_.arm();
  EngineEvent ev{};
  ev.type = EventType::KillActivated;
  ev.ts = clock_.now().ns;
  journal_.wait_durable(journal_event(ev));  // the kill must be durable before we act on it
  for (const ClOrdId id : oms_.open_orders()) {
    if (const Order* o = oms_.get(id)) gateway_.cancel(*o, link_);
  }
  pump();
}

void TradingEngine::disarm_kill() {
  kill_.disarm();
  EngineEvent ev{};
  ev.type = EventType::KillDeactivated;
  ev.ts = clock_.now().ns;
  journal_event(ev);
}

std::optional<Price> TradingEngine::mid_of(InstrumentId id) {
  const OrderBook& b = books_[id.value];
  const auto bid = b.best_bid();
  const auto ask = b.best_ask();
  if (!bid || !ask) return std::nullopt;
  return Price{(bid->paise + ask->paise) / 2};
}

EngineEvent TradingEngine::order_event(EventType t, ClOrdId id, const OrderIntent& in,
                                       Timestamp now) const {
  EngineEvent ev{};
  ev.type = t;
  ev.clordid = id.value;
  ev.instrument = in.instrument.value;
  ev.side = side_code(in.side);
  ev.price = in.price.paise;
  ev.qty = in.qty.value;
  ev.ts = now.ns;
  return ev;
}

std::uint64_t TradingEngine::journal_event(const EngineEvent& ev) {
  JournalRecord rec{};
  rec.seq = event_seq_++;
  rec.timestamp_ns = ev.ts;
  rec.type = static_cast<std::uint16_t>(ev.type);
  rec.payload.resize(sizeof(EngineEvent));
  std::memcpy(rec.payload.data(), &ev, sizeof(EngineEvent));
  return journal_.append(rec);
}

// Server Crash then Recover the state from JOURNAL file
// This replays the journal and reconstructs the RecoveryManager state
// state_[101] = false;
// state_[102] = true;
// state_[103] = false;

void TradingEngine::recover_from(const std::string& journal_path) {
  
  recovery_.clear();
  
  FileJournal::replay(journal_path, [this](const JournalRecord& rec) {
    EngineEvent ev{};
    if (rec.payload.size() == sizeof(EngineEvent)) {
      std::memcpy(&ev, rec.payload.data(), sizeof(EngineEvent));
      apply_event(ev);
    }
  });
}

void TradingEngine::apply_event(const EngineEvent& ev) {
  const ClOrdId id{ev.clordid};
  const Side side = side_from_code(ev.side);
  const InstrumentId inst{ev.instrument};

  switch (ev.type) {
    case EventType::OrderCreated:
      oms_.create_with_id(id, OrderIntent{inst, side, Price{ev.price}, Qty{ev.qty}},
                          Timestamp{ev.ts});
      break;
    case EventType::OrderRiskRejected:
      oms_.mark_rejected(id, ev.reason);
      break;
    case EventType::OrderSent:
      oms_.mark_sent(id);
      recovery_.note_sent(id);
      gateway_.mark_already_sent(id);  // never resend a live order after restart
      break;
    case EventType::OrderAcked: {
      proto::ReportMessage r{};
      r.clordid = id;
      r.type = proto::ReportType::Ack;
      r.exch_order = OrderId{ev.exch_order};
      oms_.apply_report(r);
      recovery_.note_terminal(id);
      break;
    }
    case EventType::OrderFilled: {
      proto::ReportMessage r{};
      r.clordid = id;
      r.type = proto::ReportType::Fill;
      r.fill_price = Price{ev.price};
      r.fill_qty = Qty{ev.qty};
      oms_.apply_report(r);
      portfolio_.on_fill(inst, side, Price{ev.price}, Qty{ev.qty});
      recovery_.note_terminal(id);
      break;
    }
    case EventType::OrderCanceled: {
      proto::ReportMessage r{};
      r.clordid = id;
      r.type = proto::ReportType::Canceled;
      oms_.apply_report(r);
      recovery_.note_terminal(id);
      break;
    }
    case EventType::OrderRejectedByExchange: {
      proto::ReportMessage r{};
      r.clordid = id;
      r.type = proto::ReportType::Reject;
      oms_.apply_report(r);
      recovery_.note_terminal(id);
      break;
    }
    case EventType::KillActivated:
      kill_.arm();
      break;
    case EventType::KillDeactivated:
      kill_.disarm();
      break;
    case EventType::LimitChanged:
      break;  // limit hot-reload lands with the control path
  }
}

}  // namespace brindco
