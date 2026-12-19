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
  // The engine owns gap recovery (via the MarketDataHandler + this port); the harness is only the
  // TCP-2-equivalent transport that replays the stored stream on request.
  recovery_ = std::make_unique<InProcessRecoveryLink>(stream_);
  engine_->set_recovery_link(recovery_.get());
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

  for (const auto& m : stream_) {
    exchange_.apply_md(m);  // the exchange's book is always complete (ground truth)

    const bool dropped = cfg_.feed_drop_prob > 0.0 && unit() < cfg_.feed_drop_prob;
    if (dropped) {
      ++r.feed_drops;
      continue;  // the engine never receives this packet; a later packet triggers gap recovery
    }
    // The engine detects any gap (via the MarketDataHandler) and recovers it through the in-process
    // link before delivering this message — recovery is no longer the harness's job.
    deliver(m);
  }

  // End-of-day completeness: a trailing run of dropped packets has no later packet to trigger
  // detection, so deliver whatever the engine has not yet seen, in order (the TCP-2 role at close).
  if (!stream_.empty()) {
    const ChannelId ch = stream_.back().channel;
    for (std::uint64_t s = engine_->md_expected_seq(ch); s >= 1 && s <= stream_.size(); ++s) {
      deliver(stream_[static_cast<std::size_t>(s - 1)]);
      ++r.retransmitted;
    }
  }
  r.retransmitted += recovery_->served();  // mid-stream gaps healed by the engine via the link

  r.messages = stream_.size();
  r.opportunities = opportunities_.size();
  r.orders_sent = engine_->gateway().sent_count();
  return r;
}

}  // namespace brindco::driver
