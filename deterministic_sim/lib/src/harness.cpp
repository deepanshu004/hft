#include <deterministic_sim/harness.hpp>

#include <limits>
#include <random>
#include <utility>

namespace brindco::driver {

Harness::Harness(HarnessConfig cfg) : cfg_(std::move(cfg)), gen_(cfg_.stream) {
  stream_.reserve(cfg_.stream.total_messages);
  gen_.generate([this](const proto::MdMessage& m) { stream_.push_back(m); });
  opportunities_ = gen_.opportunities();

  if (cfg_.async_journal) {
    journal_ = std::make_unique<AsyncJournal>(cfg_.journal_path);  // L1: group commit
  } else {
    journal_ = std::make_unique<FileJournal>(cfg_.journal_path);   // baseline: sync F_FULLFSYNC
  }
  link_ = std::make_unique<InProcessExchangeLink>(exchange_);
  engine_ = std::make_unique<TradingEngine>(cfg_.engine, *link_, *journal_, clock_);
  link_->set_engine(engine_.get());
  if (cfg_.measure_latency) engine_->enable_latency_timing(true);
}

void Harness::deliver(const proto::MdMessage& m) {
  clock_.set(Timestamp{m.exch_ts_ns});
  engine_->on_market_data(m);
}

RunResult Harness::run() {
  RunResult r{};
  std::mt19937_64 frng(cfg_.feed_fault_seed);
  const auto unit = [&frng]() {
    return static_cast<double>(frng()) / static_cast<double>(std::numeric_limits<std::uint64_t>::max());
  };

  std::uint64_t engine_expected = 1;  // next market-data sequence the engine expects
  for (const auto& m : stream_) {
    exchange_.apply_md(m);  // the exchange's book is always complete (ground truth)

    const bool dropped = cfg_.feed_drop_prob > 0.0 && unit() < cfg_.feed_drop_prob;
    if (dropped) {
      ++r.feed_drops;
      continue;  // the engine never receives this packet
    }

    // On a detected gap, recover the missing packets by retransmission before delivering.
    if (m.seq.value > engine_expected) {
      for (std::uint64_t s = engine_expected; s < m.seq.value; ++s) {
        deliver(stream_[s - 1]);  // seq s lives at index s-1 (contiguous)
        ++r.retransmitted;
      }
    }
    deliver(m);
    engine_expected = m.seq.value + 1;
  }

  // Flush a trailing gap (if the last packets were dropped).
  for (std::uint64_t s = engine_expected; s <= stream_.size(); ++s) {
    deliver(stream_[s - 1]);
    ++r.retransmitted;
  }

  r.messages = stream_.size();
  r.opportunities = opportunities_.size();
  r.orders_sent = engine_->gateway().sent_count();
  return r;
}

}  // namespace brindco::driver
