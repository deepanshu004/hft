#include <exchange_simulator/stream_generator.hpp>

#include <algorithm>

namespace brindco::sim {

StreamGenerator::StreamGenerator(StreamSpec spec) : spec_(spec), rng_(spec_.seed) {}

void StreamGenerator::generate(const Sink& sink) {
  stats_ = Stats{};
  opportunities_.clear();
  pending_.clear();
  pending_head_ = 0;
  rng_.seed(spec_.seed);
  stock_book_ = RestingBook{};
  future_book_ = RestingBook{};
  stock_live_ = LiveSet{};
  future_bid_id_.reset();
  future_ask_id_.reset();
  next_oid_ = 1;
  next_seq_ = 1;

  const std::size_t total = spec_.total_messages;
  const std::size_t burst = spec_.burst_messages;
  const std::size_t num_opps = spec_.opportunity_target + spec_.opportunity_margin;
  const std::size_t stride =
      std::max<std::size_t>(16, total / std::max<std::size_t>(1, num_opps));
  const std::size_t disloc_phase = 200 % stride;
  const std::size_t fair_phase = stride / 2;
  const std::size_t warmup = 128;

  std::int64_t ts = 0;
  std::size_t disloc_count = 0;

  // Seed an initial fair future quote (drains over the first couple of iterations).
  schedule_future_update(/*dislocate=*/false, /*direction=*/0);

  for (std::size_t i = 0; i < total; ++i) {
    const bool burst_phase = i < burst;

    if (i >= warmup && pending_head_ == pending_.size()) {
      const std::size_t phase = i % stride;
      if (phase == disloc_phase) {
        const int dir = (disloc_count % 2 == 0) ? +1 : -1;
        schedule_future_update(/*dislocate=*/true, dir);
        ++disloc_count;
      } else if (phase == fair_phase) {
        schedule_future_update(/*dislocate=*/false, 0);
      }
    }

    if (pending_head_ < pending_.size()) {
      emit_future_op(sink, pending_[pending_head_], ts);
      ++pending_head_;
      if (pending_head_ == pending_.size()) {
        pending_.clear();
        pending_head_ = 0;
      }
    } else {
      emit_stock_message(sink, burst_phase, ts);
    }

    if (i == 0) stats_.first_ts = ts;
    if (i == burst) stats_.burst_boundary_ts = ts;
    stats_.last_ts = ts;
    ts += burst_phase ? spec_.burst_interval_ns : spec_.steady_interval_ns;
    ++stats_.total;
  }
}

void StreamGenerator::schedule_future_update(bool dislocate, int direction) {
  const std::int64_t basis = spec_.fair_basis.paise;
  const std::int64_t mid = spec_.stock_mid.paise;
  const std::int64_t tick = spec_.tick.paise;
  const std::int64_t threshold = spec_.arb_threshold.paise;
  const std::int64_t margin = spec_.disloc_margin.paise;

  // Size the dislocation against the ACTUAL stock top of book, not the constant mid: the
  // stock's best bid/ask drift as trades consume the top, so pricing off mid would often
  // leave the executable edge below threshold. Stock tops are stable across the few
  // iterations these ops drain over (we emit only future ops meanwhile), so the edge at the
  // log instant is exactly threshold + margin.
  const auto sa = stock_book_.best_ask();
  const auto sb = stock_book_.best_bid();
  const std::int64_t stock_ask = sa ? sa->paise : (mid + tick);
  const std::int64_t stock_bid = sb ? sb->paise : (mid - tick);

  std::int64_t bid_v;
  std::int64_t ask_v;
  if (!dislocate) {
    bid_v = mid + basis - tick;
    ask_v = mid + basis + tick;
  } else if (direction > 0) {
    bid_v = stock_ask + basis + threshold + margin;  // future rich: sell future / buy stock
    ask_v = bid_v + tick;
  } else {
    ask_v = stock_bid + basis - threshold - margin;  // future cheap: sell stock / buy future
    bid_v = ask_v - tick;
  }
  const Price bid_px{bid_v};
  const Price ask_px{ask_v};

  if (future_ask_id_) {
    pending_.push_back(
        FutureOp{proto::MdType::Cancel, Side::Sell, *future_ask_id_, future_ask_px_, future_qty_, false});
  }
  if (future_bid_id_) {
    pending_.push_back(
        FutureOp{proto::MdType::Cancel, Side::Buy, *future_bid_id_, future_bid_px_, future_qty_, false});
  }
  pending_.push_back(FutureOp{proto::MdType::Add, Side::Buy, OrderId{0}, bid_px, future_qty_, false});
  pending_.push_back(
      FutureOp{proto::MdType::Add, Side::Sell, OrderId{0}, ask_px, future_qty_, dislocate});
}

void StreamGenerator::emit_future_op(const Sink& sink, FutureOp op, std::int64_t ts) {
  proto::MdMessage m{};
  m.channel = spec_.channel;
  m.seq = SeqNum{next_seq_++};
  m.instrument = spec_.future;
  m.type = op.type;
  m.side = op.side;
  m.price = op.price;
  m.exch_ts_ns = ts;

  if (op.type == proto::MdType::Cancel) {
    future_book_.cancel(op.id);
    if (future_ask_id_ && *future_ask_id_ == op.id) future_ask_id_.reset();
    if (future_bid_id_ && *future_bid_id_ == op.id) future_bid_id_.reset();
    m.book_order = op.id;
    m.qty = op.qty;
    ++stats_.cancels;
  } else {
    const OrderId id{next_oid_++};
    future_book_.add(id, op.side, op.price, op.qty);
    if (op.side == Side::Buy) {
      future_bid_id_ = id;
      future_bid_px_ = op.price;
    } else {
      future_ask_id_ = id;
      future_ask_px_ = op.price;
    }
    future_qty_ = op.qty;
    m.book_order = id;
    m.qty = op.qty;
    ++stats_.adds;
    if (op.log_opportunity) maybe_log_opportunity(ts);
  }
  sink(m);
}

void StreamGenerator::emit_stock_message(const Sink& sink, bool burst, std::int64_t ts) {
  proto::MdMessage m{};
  m.channel = spec_.channel;
  m.seq = SeqNum{next_seq_++};
  m.instrument = spec_.stock;
  m.exch_ts_ns = ts;

  enum MsgKind { ADD, CANCEL, MODIFY, TRADE };
  MsgKind kind;
  if (stock_live_.empty()) {
    kind = ADD;
  } else {
    const int roll = static_cast<int>(rand_below(100));
    if (roll < spec_.pct_add) {
      kind = ADD;
    } else if (roll < spec_.pct_add + spec_.pct_cancel) {
      kind = CANCEL;
    } else if (roll < spec_.pct_add + spec_.pct_cancel + spec_.pct_modify) {
      kind = MODIFY;
    } else {
      kind = TRADE;
    }
  }

  const std::int64_t mid = spec_.stock_mid.paise;
  const std::int64_t tick = spec_.tick.paise;

  switch (kind) {
    case ADD: {
      const Side side = (rand_u64() & 1U) ? Side::Buy : Side::Sell;
      const std::size_t span = burst ? spec_.burst_price_span : spec_.steady_price_span;
      const std::int64_t k = static_cast<std::int64_t>(1 + rand_below(span));
      std::int64_t px = (side == Side::Buy) ? (mid - k * tick) : (mid + k * tick);
      if (side == Side::Buy) {
        if (const auto ba = stock_book_.best_ask()) px = std::min(px, ba->paise - tick);
      } else {
        if (const auto bb = stock_book_.best_bid()) px = std::max(px, bb->paise + tick);
      }
      if (px <= 0) px = tick;
      const Qty qty{static_cast<std::int64_t>(1 + rand_below(spec_.max_order_qty))};
      const OrderId id{next_oid_++};
      stock_book_.add(id, side, Price{px}, qty);
      stock_live_.add(id);
      m.type = proto::MdType::Add;
      m.side = side;
      m.book_order = id;
      m.price = Price{px};
      m.qty = qty;
      ++stats_.adds;
      break;
    }
    case CANCEL: {
      const OrderId id = stock_live_.pick(rand_u64());
      const auto ro = stock_book_.get(id);
      stock_book_.cancel(id);
      stock_live_.remove(id);
      m.type = proto::MdType::Cancel;
      m.side = ro ? ro->side : Side::Buy;
      m.book_order = id;
      m.price = ro ? ro->price : Price{mid};
      m.qty = ro ? ro->qty : Qty{0};
      ++stats_.cancels;
      break;
    }
    case MODIFY: {
      const OrderId id = stock_live_.pick(rand_u64());
      const auto ro = stock_book_.get(id);
      const Qty nq{static_cast<std::int64_t>(1 + rand_below(spec_.max_order_qty))};
      stock_book_.modify(id, nq);
      m.type = proto::MdType::Modify;
      m.side = ro ? ro->side : Side::Buy;
      m.book_order = id;
      m.price = ro ? ro->price : Price{mid};
      m.qty = nq;
      ++stats_.modifies;
      break;
    }
    case TRADE: {
      const Side hit = (rand_u64() & 1U) ? Side::Buy : Side::Sell;
      auto top = stock_book_.top(hit);
      if (!top) top = stock_book_.top(opposite(hit));
      const std::int64_t avail = top->qty.value;
      const std::int64_t traded =
          (avail > 1) ? static_cast<std::int64_t>(1 + rand_below(static_cast<std::size_t>(avail)))
                      : avail;
      if (traded >= avail) {
        stock_book_.cancel(top->id);
        stock_live_.remove(top->id);
      } else {
        stock_book_.modify(top->id, Qty{avail - traded});
      }
      m.type = proto::MdType::Trade;
      m.side = top->side;
      m.book_order = top->id;
      m.price = top->price;
      m.qty = Qty{traded};
      ++stats_.trades;
      break;
    }
  }

  if (burst) {
    stats_.max_stock_depth_bid =
        std::max(stats_.max_stock_depth_bid, stock_book_.depth(Side::Buy));
    stats_.max_stock_depth_ask =
        std::max(stats_.max_stock_depth_ask, stock_book_.depth(Side::Sell));
  }

  sink(m);
}

void StreamGenerator::maybe_log_opportunity(std::int64_t ts) {
  const auto sb = stock_book_.best_bid();
  const auto sa = stock_book_.best_ask();
  const auto fb = future_book_.best_bid();
  const auto fa = future_book_.best_ask();
  if (!(sb && sa && fb && fa)) return;

  const std::int64_t basis = spec_.fair_basis.paise;
  const std::int64_t edge_a = fb->paise - sa->paise - basis;  // sell future, buy stock
  const std::int64_t edge_b = sb->paise + basis - fa->paise;  // sell stock, buy future

  std::int64_t edge;
  int dir;
  if (edge_a >= edge_b) {
    edge = edge_a;
    dir = +1;
  } else {
    edge = edge_b;
    dir = -1;
  }
  if (edge > spec_.arb_threshold.paise) {
    opportunities_.push_back(Opportunity{ts, dir, *sb, *sa, *fb, *fa, edge});
  }
}

}  // namespace brindco::sim
