#include <trading_system/mmap_output_pipeline.hpp>

#include <pipeline/spin_wait.hpp>
#include <telemetry/stage_timers.hpp>  // mono_ns()

namespace brindco {

MmapOutputPipeline::MmapOutputPipeline(std::string journal_path, ExchangeLink& link,
                                       MmapJournal::Config jcfg)
    : journal_(std::move(journal_path), jcfg), link_(link) {
  sender_thread_ = std::thread([this] { sender_run(); });
}

MmapOutputPipeline::~MmapOutputPipeline() {
  stop_.store(true, std::memory_order_release);
  if (sender_thread_.joinable()) sender_thread_.join();
}

std::uint64_t MmapOutputPipeline::publish_journal_only(std::uint64_t seq, const EngineEvent& ev) {
  if (!metrics_enabled_)
    return journal_.append(seq, ev.ts, static_cast<std::uint16_t>(ev.type), &ev, sizeof(EngineEvent));
  const std::uint64_t t0 = mono_ns();
  const std::uint64_t off =
      journal_.append(seq, ev.ts, static_cast<std::uint16_t>(ev.type), &ev, sizeof(EngineEvent));
  metrics_.journal_append.record(mono_ns() - t0);
  ++metrics_.appended;
  return off;
}

std::uint64_t MmapOutputPipeline::publish_order(std::uint64_t seq, const EngineEvent& ev,
                                                const proto::OrderMessage& order,
                                                std::uint64_t tick_arrival_ns) {
  // Write-ahead: the event is in the page cache before the order can be seen by the sender.
  const std::uint64_t t0 = metrics_enabled_ ? mono_ns() : 0;
  const std::uint64_t off =
      journal_.append(seq, ev.ts, static_cast<std::uint16_t>(ev.type), &ev, sizeof(EngineEvent));
  if (metrics_enabled_) {
    metrics_.journal_append.record(mono_ns() - t0);
    ++metrics_.appended;
  }

  SendItem item{order, tick_arrival_ns};
  if (!send_ring_.try_push(item)) {  // ring full (never in steady state) -> backpressure, no lock
    if (metrics_enabled_) ++metrics_.backpressure;
    pipeline::SpinWait sw;
    while (!send_ring_.try_push(item)) sw.pause();
  }
  ++pushed_total_;
  return off;
}

void MmapOutputPipeline::sender_run() {
  pipeline::SpinWait sw;
  SendItem item;
  for (;;) {
    if (send_ring_.try_pop(item)) {
      sw.reset();
      try {
        link_.send(item.order);
        if (metrics_enabled_) {
          metrics_.tick_to_wire.record(mono_ns() - item.tick_arrival_ns);
          ++metrics_.sent;
        }
      } catch (...) {
        // The order is already page-cache durable as OrderSent, so a failed transmission is an
        // in-flight order for reconciliation (TCP 2 / mass status) to resolve on restart — never a
        // lost or double write.
        if (metrics_enabled_) ++metrics_.send_failures;
      }
      sent_total_.fetch_add(1, std::memory_order_release);
      continue;
    }
    if (stop_.load(std::memory_order_acquire)) break;  // ring drained and producer done
    sw.pause();
  }
}

void MmapOutputPipeline::drain() {
  pipeline::SpinWait sw;
  while (sent_total_.load(std::memory_order_acquire) < pushed_total_) sw.pause();
  journal_.wait_synced(journal_.cached_bytes());  // everything also device-durable before return
}

void MmapOutputPipeline::enable_metrics(bool on, std::size_t reserve_n) {
  metrics_enabled_ = on;
  if (on && reserve_n) {
    metrics_.tick_to_wire = Histogram(reserve_n);
    metrics_.journal_append = Histogram(reserve_n);
  }
}

}  // namespace brindco
