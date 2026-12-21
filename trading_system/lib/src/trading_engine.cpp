#include <trading_system/trading_engine.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>
#include <journal/file_journal.hpp>
#include <journal/mmap_journal.hpp>
#include <pipeline/spin_wait.hpp>
#include <trading_system/async_output_pipeline.hpp>
#include <trading_system/mmap_output_pipeline.hpp>
#include <cstdio>
#include <cinttypes>
namespace brindco {

namespace {
constexpr std::uint8_t kKillReason = 255;           // order rejected BECAUSE the kill is armed
constexpr std::uint8_t kKillCauseRunaway = 1;        // KillActivated cause: auto-trip on a runaway
std::uint8_t side_code(Side s) { return s == Side::Buy ? 0u : 1u; }
Side side_from_code(std::uint8_t c) { return c == 0 ? Side::Buy : Side::Sell; }
}  // namespace

TradingEngine::TradingEngine(EngineConfig cfg, ExchangeLink& link, Journal& journal, Clock& clock)
    : cfg_(std::move(cfg)),
      link_(link),
      journal_(journal),
      clock_(clock),
      strategy_(cfg_.strategy),
      risk_(cfg_.risk_limits, cfg_.restricted),
      oms_(cfg_.engine_id) {
  books_[cfg_.stock.value];   // ensure both books exist for strategy evaluation
  books_[cfg_.future.value];
}

void TradingEngine::on_market_data(const proto::MdMessage& m) {
  
// std::fprintf(stderr,
//         "MarketData {\n"
//         "  channel: %u\n"
//         "  seq: %" PRIu64 "\n"
//         "  instrument: %" PRIu32 "\n"
//         "  type: %d\n"
//         "  side: %d\n"
//         "  book_order: %" PRIu64 "\n"
//         "  price: %" PRId64 "\n"
//         "  qty: %" PRId64 "\n"
//         "  exch_ts_ns: %" PRId64 "\n"
//         "}\n",
//         static_cast<unsigned>(m.channel.value),
//         m.seq.value,
//         m.instrument.value,
//         static_cast<int>(m.type),
//         static_cast<int>(m.side),
//         m.book_order.value,
//         m.price.paise,
//         m.qty.value,
//         m.exch_ts_ns
//     );

  const bool timing = timers_.enabled;
  const std::uint64_t t0 = timing ? mono_ns() : 0;

  // The MarketDataHandler is the SINGLE OWNER of sequence / duplicate / gap detection. It returns
  // the message plus its status (Ok / Duplicate / Gap{from,to}); no caller re-implements this.
  const auto d = mdh_.on_message(m);
  if (d.status == MarketDataHandler::Status::Duplicate) return;  // stale/replayed tick -> drop

  const std::uint64_t t1 = timing ? mono_ns() : 0;
  if (timing) timers_.feed_decode.record(t1 - t0);

  // On a gap the engine ORCHESTRATES recovery: ask the recovery link to retransmit the missing
  // range, backfill the book with it (book only — we never trade on replayed ticks), and keep the
  // feed out-of-sync until it is proven whole. A rare cold path; it is bucketed under book_update.
  if (d.status == MarketDataHandler::Status::Gap) {
    ++gaps_detected_;
    recover_gap(m.channel, d.gap_from, d.gap_to);
  }

  books_[m.instrument.value].apply(d.msg);
  const std::uint64_t t2 = timing ? mono_ns() : 0;
  if (timing) timers_.book_update.record(t2 - t1);

  // Block the strategy until the book is fully synchronized: an open gap on any channel means the
  // arb's view of the stock/future books is untrustworthy, so we suppress signal generation.
  std::optional<Signal> sig;
  if (out_of_sync_channels_.empty()) {
    sig = strategy_.evaluate(books_[cfg_.stock.value], books_[cfg_.future.value]);
  }
  const std::uint64_t t3 = timing ? mono_ns() : 0;
  if (timing) timers_.strategy.record(t3 - t2);

  // Throttled progress log. on_market_data runs once per tick (up to ~1M times in the demo), so
  // printing every tick would flood the console and distort the latency measurements above.
  // Log the first applied tick, then one line every 100k.
  ++md_count_;
  if (md_count_ == 1 || md_count_ % 100000 == 0) {
    const auto bid = books_[cfg_.stock.value].best_bid();
    const auto ask = books_[cfg_.stock.value].best_ask();
    std::fprintf(stderr,
                 "[engine] on_market_data applied=%llu  seq=%llu instrument=%u  stock_book bid=%lld ask=%lld\n",
                 static_cast<unsigned long long>(md_count_),
                 static_cast<unsigned long long>(m.seq.value), m.instrument.value,
                 bid ? static_cast<long long>(bid->paise) : -1,
                 ask ? static_cast<long long>(ask->paise) : -1);
  }

  if (sig) {
    // Log the first signal and then every 500th, so an active strategy does not spam the console.
    ++sig_count_;
    if (sig_count_ == 1 || sig_count_ % 500 == 0) {
      std::fprintf(stderr,
                   "[engine] signal #%llu at seq=%llu  direction=%d edge=%lld paise -> sending orders\n",
                   static_cast<unsigned long long>(sig_count_),
                   static_cast<unsigned long long>(m.seq.value), sig->direction,
                   static_cast<long long>(sig->edge_paise));
    }
    tick_start_ns_ = t0;
    on_signal(*sig);
  }

  // This processes all pending execution reports stored in the engine's internal report queue.
  pump();
}

// Synchronous market-data gap recovery. The MarketDataHandler has already reported the missing
// range; here the engine asks the recovery link (TCP 2 / in-process) to retransmit it and
// backfills the book in sequence order, WITHOUT running the strategy on those replayed ticks. The
// channel is marked out-of-sync up front and cleared only if the full range comes back — so a
// missing recovery link, or a short reply, leaves the strategy suppressed (fail-safe). This runs
// on the single writer thread; live messages queue at the edge and are processed once we return.
void TradingEngine::recover_gap(ChannelId channel, std::uint64_t from, std::uint64_t to) {
  out_of_sync_channels_.insert(channel.value);  // suppress trading until the feed is whole again
  if (!recovery_link_) return;                   // no recovery wired -> stay out-of-sync (fail-safe)
  const std::uint64_t need = (to >= from) ? (to - from + 1) : 0;
  const auto msgs = recovery_link_->request(channel, from, to);
  for (const auto& mm : msgs) {
    books_[mm.instrument.value].apply(mm);  // backfill, in sequence order; no strategy, no trading
    ++md_recovered_;
  }
  if (msgs.size() >= need) out_of_sync_channels_.erase(channel.value);  // gap healed
}

// Runaway circuit breaker. A strategy bug that floods orders hits the risk rate limit; each such
// rejection lands here. After kill_on_consecutive_rate_rejects of them in a row (any admitted order
// resets the streak), auto-arm the kill switch: set the flag — which blocks every subsequent order
// immediately — and journal WHY, so the audit trail explains the halt. No auto-disarm; an operator
// re-arms after investigating. We do NOT run the heavy cancel-open-orders path reentrantly here —
// that stays in the manual arm_kill(); this just stops new flow.
void TradingEngine::note_risk_reject(RiskReject reason) {
  if (reason != RiskReject::Rate) return;                 // only the rate wall signals a runaway
  if (cfg_.kill_on_consecutive_rate_rejects == 0) return;  // breaker disabled (default)
  ++consecutive_rate_rejects_;
  if (consecutive_rate_rejects_ < cfg_.kill_on_consecutive_rate_rejects) return;
  if (kill_.armed()) return;                               // already halted
  kill_.arm();
  EngineEvent ev{};
  ev.type = EventType::KillActivated;
  ev.reason = kKillCauseRunaway;
  ev.ts = clock_.now().ns;
  journal_event(ev);
}

void TradingEngine::on_signal(const Signal& sig) {
  if (pipelined()) { on_signal_pipelined(sig); return; }  // L2/L3 async output path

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
      note_risk_reject(verdict.error());  // runaway breaker may auto-arm the kill from here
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
    consecutive_rate_rejects_ = 0;  // a healthy admit breaks the runaway streak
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

// L2/L3: the same decision pipeline (create -> risk -> kill -> admit), but instead of blocking on
// a durability barrier and sending inline, the engine PUBLISHES each admitted order (and every
// event) to the attached async pipeline and returns. Durability and the network move to dedicated
// threads; the engine thread's cost is just compute (tick-to-decision). In-flight orders are
// reserved against the position limit so racing ahead of fills cannot over-trade. The publish_*
// helpers route to whichever sink is attached (L2 ring vs L3 mmap); the logic here is identical.
void TradingEngine::on_signal_pipelined(const Signal& sig) {
  const Timestamp now = clock_.now();
  const bool timing = timers_.enabled;

  for (const auto& leg : sig.legs) {
    const OrderIntent intent{leg.instrument, leg.side, leg.price, leg.qty};
    const ClOrdId id = oms_.create(intent, now);
    publish_journal_only(order_event(EventType::OrderCreated, id, intent, now));

    const auto ref = mid_of(leg.instrument);
    const Qty pos{position_with_reservation(leg.instrument)};  // position + in-flight reservation

    const std::uint64_t r0 = timing ? mono_ns() : 0;
    const auto verdict = risk_.check(intent, pos, ref, now);
    const std::uint64_t r1 = timing ? mono_ns() : 0;
    if (timing) timers_.risk.record(r1 - r0);

    if (!verdict) {
      const auto reason = static_cast<std::uint8_t>(verdict.error());
      oms_.mark_rejected(id, reason);
      EngineEvent ev = order_event(EventType::OrderRiskRejected, id, intent, now);
      ev.reason = reason;
      publish_journal_only(ev);
      note_risk_reject(verdict.error());  // runaway breaker may auto-arm the kill from here
      continue;
    }
    if (kill_.armed()) {  // structurally unbypassable: checked before any order is published
      oms_.mark_rejected(id, kKillReason);
      EngineEvent ev = order_event(EventType::OrderRiskRejected, id, intent, now);
      ev.reason = kKillReason;
      publish_journal_only(ev);
      continue;
    }

    // Admit: record the order as sent (OMS + recovery + gateway idempotency) WITHOUT touching
    // the network here, reserve its quantity, then publish the durable OrderSent carrying the
    // order. The sender thread transmits it once the durability watermark passes it.
    oms_.mark_sent(id);
    recovery_.note_sent(id);
    gateway_.mark_already_sent(id);
    reserve_inflight(id, leg.instrument, leg.side, leg.qty);
    consecutive_rate_rejects_ = 0;  // a healthy admit breaks the runaway streak

    proto::OrderMessage m{};
    m.clordid = id;
    m.type = proto::OrdMsgType::New;
    m.instrument = leg.instrument;
    m.side = leg.side;
    m.price = leg.price;
    m.qty = leg.qty;
    publish_order(order_event(EventType::OrderSent, id, intent, now), m, tick_start_ns_);
  }

  // The honest engine-side metric: tick received -> decision published. It does NOT include the
  // durability wait (that is now the sender's tick-to-wire), so the two are reported separately.
  if (timing) timers_.tick_to_decision.record(mono_ns() - tick_start_ns_);
}

void TradingEngine::publish_journal_only(const EngineEvent& ev) {
  if (l3_) { l3_->publish_journal_only(event_seq_++, ev); return; }  // L3: mmap append
  OutboundCommand c{};
  c.journal_seq = event_seq_++;
  c.event = ev;
  c.has_order = false;
  out_pipeline_->publish(c);
}

void TradingEngine::publish_order(const EngineEvent& ev, const proto::OrderMessage& order,
                                  std::uint64_t tick_arrival_ns) {
  if (l3_) {  // L3: write-ahead the event (page-cache durable), then hand the order to the sender
    l3_->publish_order(event_seq_++, ev, order, tick_arrival_ns);
    return;
  }
  OutboundCommand c{};
  c.journal_seq = event_seq_++;
  c.event = ev;
  c.has_order = true;
  c.order = order;
  c.tick_arrival_ns = tick_arrival_ns;
  out_pipeline_->publish(c);
}

std::int64_t TradingEngine::position_with_reservation(InstrumentId id) const {
  std::int64_t p = portfolio_.position(id).value;
  const auto it = reserved_.find(id.value);
  if (it != reserved_.end()) p += it->second;
  return p;
}

void TradingEngine::reserve_inflight(ClOrdId id, InstrumentId inst, Side side, Qty qty) {
  const std::int64_t signed_qty = (side == Side::Buy) ? qty.value : -qty.value;
  reserved_[inst.value] += signed_qty;
  order_reserved_[id.value] += signed_qty;
}

void TradingEngine::release_on_fill(ClOrdId id, InstrumentId inst, Side side, Qty fill_qty) {
  const std::int64_t f = (side == Side::Buy) ? fill_qty.value : -fill_qty.value;
  reserved_[inst.value] -= f;  // the filled part is now real position, no longer reserved
  const auto it = order_reserved_.find(id.value);
  if (it != order_reserved_.end()) it->second -= f;
}

void TradingEngine::release_inflight(ClOrdId id, InstrumentId inst) {
  const auto it = order_reserved_.find(id.value);
  if (it == order_reserved_.end()) return;
  reserved_[inst.value] -= it->second;  // release whatever is still reserved for this order
  order_reserved_.erase(it);
}

std::int64_t TradingEngine::reserved_qty(InstrumentId id) const {
  const auto it = reserved_.find(id.value);
  return it == reserved_.end() ? 0 : it->second;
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
      if (pipelined()) {  // L2/L3: the filled part is now real position; release its reservation
        release_on_fill(r.clordid, o->intent.instrument, o->intent.side, r.fill_qty);
        if (r.type == proto::ReportType::Fill) release_inflight(r.clordid, o->intent.instrument);
      }
      ev.type = EventType::OrderFilled;
      ev.price = r.fill_price.paise;
      ev.qty = r.fill_qty.value;
      if (r.type == proto::ReportType::Fill) recovery_.note_terminal(r.clordid);
      journal_event(ev);
      break;
    case proto::ReportType::Canceled:
      if (pipelined()) release_inflight(r.clordid, o->intent.instrument);  // L2/L3: order gone
      ev.type = EventType::OrderCanceled;
      recovery_.note_terminal(r.clordid);
      journal_event(ev);
      break;
    case proto::ReportType::Reject:
      if (pipelined()) release_inflight(r.clordid, o->intent.instrument);  // L2/L3: order gone
      ev.type = EventType::OrderRejectedByExchange;
      recovery_.note_terminal(r.clordid);
      journal_event(ev);
      break;
  }
}

void TradingEngine::deliver_report(const proto::ReportMessage& r) {
  // Producer side (ingress/sender thread, or the engine thread in L1). Only the ring is touched
  // here — never engine state. The ring is sized to never fill between pumps; the spin matters
  // only in the threaded case, where the engine thread is concurrently draining as consumer.
  if (report_q_.try_push(r)) return;
  pipeline::SpinWait sw;
  while (!report_q_.try_push(r)) sw.pause();
}

void TradingEngine::pump() {
  // Consumer side (engine thread only). Drains the ring and folds each report into engine state.
  proto::ReportMessage r;
  while (report_q_.try_pop(r)) on_exec_report(r);
}

void TradingEngine::arm_kill() {
  kill_.arm();  // blocks every new order from this point (checked before any publish/send)
  EngineEvent ev{};
  ev.type = EventType::KillActivated;
  ev.ts = clock_.now().ns;
  const std::uint64_t seq = journal_event(ev);  // seq (L1/L2) or byte offset (L3)
  if (l3_) {
    // Safety-critical: wait for the kill record to be DEVICE-durable (msync), not just page-cache
    // durable, before we rely on it — the one place L3 pays for the stronger guarantee. The flag
    // already blocks new orders; resting in-flight orders are resolved by reconciliation on
    // restart, and we never touch the link from this thread (the sender owns it).
    l3_->wait_synced(seq);
  } else if (out_pipeline_) {
    // The kill must be durable before we act on it. The flag already blocks new orders; resting
    // in-flight orders are resolved by reconciliation (TCP 2) on the recovery path, and routing
    // their cancels through the sender is future work — we never touch the link from this
    // thread in L2 (the sender owns it).
    while (out_pipeline_->durable_seq() < static_cast<std::int64_t>(seq)) pipeline::cpu_relax();
  } else {
    journal_.wait_durable(seq);  // the kill must be durable before we act on it
    for (const ClOrdId id : oms_.open_orders()) {
      if (const Order* o = oms_.get(id)) gateway_.cancel(*o, link_);
    }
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
  if (l3_) {  // L3: mmap append; returns the byte offset that marks this record's durability pos
    return l3_->publish_journal_only(event_seq_++, ev);
  }
  if (out_pipeline_) {  // L2: all events land in the one log via the async pipeline
    OutboundCommand c{};
    c.journal_seq = event_seq_++;
    c.event = ev;
    c.has_order = false;
    return static_cast<std::uint64_t>(out_pipeline_->publish(c));
  }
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

// Same reconstruction, but reading the L3 mmap log (which stops at the magic, not at EOF).
void TradingEngine::recover_from_mmap(const std::string& journal_path) {
  recovery_.clear();
  MmapJournal::replay(journal_path, [this](const JournalRecord& rec) {
    EngineEvent ev{};
    if (rec.payload.size() == sizeof(EngineEvent)) {
      std::memcpy(&ev, rec.payload.data(), sizeof(EngineEvent));
      apply_event(ev);
    }
  });
}

std::size_t TradingEngine::reconcile_with_exchange(const std::vector<ExchangeOrder>& exchange_open) {
  std::unordered_set<std::uint64_t> known;
  for (const ClOrdId id : oms_.all_ids()) known.insert(id.value);

  // Orders live at the venue that our replayed state never recorded = the lost-send window.
  const auto missing = OrderReconciliation::missing_at_exchange(known, exchange_open);
  for (const auto& xo : missing) {
    const Side side = xo.side;
    const InstrumentId inst = xo.instrument;

    // Re-adopt: recreate the order, mark it sent (recovery tracks it, the gateway never resends
    // it — matched by its deterministic ClOrdId), then fold in whatever the venue already did.
    oms_.create_with_id(xo.clordid, OrderIntent{inst, side, xo.price, xo.qty},
                        Timestamp{clock_.now().ns});
    oms_.mark_sent(xo.clordid);
    recovery_.note_sent(xo.clordid);
    gateway_.mark_already_sent(xo.clordid);

    if (xo.exch_order.value != 0) {  // the venue acknowledged it -> Working
      proto::ReportMessage ack{};
      ack.clordid = xo.clordid;
      ack.type = proto::ReportType::Ack;
      ack.exch_order = xo.exch_order;
      oms_.apply_report(ack);
    }
    if (xo.filled.value > 0) {  // the venue reports fills -> bring position + OMS into line
      portfolio_.on_fill(inst, side, xo.price, xo.filled);
      proto::ReportMessage fr{};
      fr.clordid = xo.clordid;
      fr.type = (xo.filled.value >= xo.qty.value) ? proto::ReportType::Fill
                                                  : proto::ReportType::PartialFill;
      fr.fill_price = xo.price;
      fr.fill_qty = xo.filled;
      oms_.apply_report(fr);
    }

    const bool fully_filled = xo.qty.value > 0 && xo.filled.value >= xo.qty.value;
    if (fully_filled) {
      recovery_.note_terminal(xo.clordid);  // not in-flight: it is done
    } else if (pipelined()) {
      const std::int64_t working = xo.qty.value - xo.filled.value;  // unfilled remainder in-flight
      if (working > 0) reserve_inflight(xo.clordid, inst, side, Qty{working});
    }
  }
  return missing.size();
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
