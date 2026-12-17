#include <trading_system/async_output_pipeline.hpp>

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

#include <journal/record_io.hpp>
#include <pipeline/spin_wait.hpp>
#include <telemetry/stage_timers.hpp>  // mono_ns()

namespace brindco {
namespace {

void write_all(int fd, const void* data, std::size_t n) {
  const auto* p = static_cast<const char*>(data);
  std::size_t left = n;
  while (left > 0) {
    const ssize_t w = ::write(fd, p, left);
    if (w < 0) {
      if (errno == EINTR) continue;
      throw std::runtime_error("output pipeline journal write failed");
    }
    left -= static_cast<std::size_t>(w);
    p += static_cast<std::size_t>(w);
  }
}

}  // namespace

AsyncOutputPipeline::AsyncOutputPipeline(std::string journal_path, ExchangeLink& link)
    : link_(link) {
  fd_ = ::open(journal_path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd_ < 0) throw std::runtime_error("cannot open journal: " + journal_path);
  journal_thread_ = std::thread([this] { journal_run(); });
  sender_thread_ = std::thread([this] { sender_run(); });
}

AsyncOutputPipeline::~AsyncOutputPipeline() {
  stop_.store(true, std::memory_order_release);
  if (journal_thread_.joinable()) journal_thread_.join();
  if (sender_thread_.joinable()) sender_thread_.join();
  if (fd_ >= 0) ::close(fd_);
}

std::int64_t AsyncOutputPipeline::publish(const OutboundCommand& cmd) {
  const std::int64_t seq = produced_ + 1;
  const std::int64_t wrap = seq - static_cast<std::int64_t>(kCapacity);

  // Backpressure: never overwrite a slot the slowest consumer has not yet released. Sized as
  // it is, steady state never reaches here; if it does, we wait rather than corrupt the ring.
  if (wrap > journal_cursor_.load() || wrap > sender_cursor_.load()) {
    if (metrics_enabled_) ++metrics_.backpressure;
    pipeline::SpinWait sw;
    while (wrap > journal_cursor_.load() || wrap > sender_cursor_.load()) sw.pause();
  }

  OutboundCommand& slot = ring_.slot(seq);
  slot = cmd;
  if (metrics_enabled_) slot.enqueue_ns = mono_ns();
  ring_.publish(seq);  // release: publishes the slot write to both consumers
  produced_ = seq;
  return seq;
}

void AsyncOutputPipeline::journal_run() {
  std::int64_t last = -1;
  pipeline::SpinWait sw;
  for (;;) {
    const std::int64_t avail = ring_.cursor();  // acquire
    if (avail <= last) {
      if (stop_.load(std::memory_order_acquire)) break;  // drained and producer done
      sw.pause();
      continue;
    }
    sw.reset();

    // Adaptive group commit: write the whole visible batch, then ONE fsync for all of it.
    for (std::int64_t s = last + 1; s <= avail; ++s) {
      const OutboundCommand& c = ring_.slot(s);
      const auto hdr = encode_journal_header(c.journal_seq, c.event.ts,
                                             static_cast<std::uint16_t>(c.event.type),
                                             static_cast<std::uint32_t>(sizeof(EngineEvent)));
      write_all(fd_, hdr.data(), hdr.size());
      write_all(fd_, &c.event, sizeof(EngineEvent));
    }
    (void)::fsync(fd_);

    if (metrics_enabled_) {
      const std::uint64_t now = mono_ns();
      for (std::int64_t s = last + 1; s <= avail; ++s)
        metrics_.journal_latency.record(now - ring_.slot(s).enqueue_ns);
      metrics_.journaled += static_cast<std::uint64_t>(avail - last);
      ++metrics_.fsync_batches;
    }

    last = avail;
    journal_cursor_.store(last);  // publish the durability watermark (release)
  }
}

void AsyncOutputPipeline::sender_run() {
  std::int64_t last = -1;
  pipeline::SpinWait sw;
  for (;;) {
    const std::int64_t durable = journal_cursor_.load();  // acquire (the watermark)
    const std::int64_t published = ring_.cursor();        // acquire
    const std::int64_t hi = durable < published ? durable : published;  // send only what's durable
    if (hi <= last) {
      if (stop_.load(std::memory_order_acquire) && last >= published) break;
      sw.pause();
      continue;
    }
    sw.reset();

    for (std::int64_t s = last + 1; s <= hi; ++s) {
      const OutboundCommand& c = ring_.slot(s);
      if (!c.has_order) continue;  // journal-only (OrderCreated, risk reject, exec reports, kill)
      try {
        link_.send(c.order);
        if (metrics_enabled_) {
          metrics_.tick_to_wire.record(mono_ns() - c.tick_arrival_ns);
          ++metrics_.sent;
        }
      } catch (...) {
        // The order is already durable as OrderSent, so a failed transmission is an in-flight
        // order for reconciliation/recovery (TCP 2) to resolve — never a lost or double write.
        if (metrics_enabled_) ++metrics_.send_failures;
      }
    }
    last = hi;
    sender_cursor_.store(last);  // release: frees the slots for the producer
  }
}

void AsyncOutputPipeline::drain() {
  pipeline::SpinWait sw;
  const std::int64_t target = ring_.cursor();
  while (sender_cursor_.load() < target || journal_cursor_.load() < target) sw.pause();
}

void AsyncOutputPipeline::enable_metrics(bool on, std::size_t reserve_n) {
  metrics_enabled_ = on;
  if (on && reserve_n) {
    metrics_.journal_latency = Histogram(reserve_n);
    metrics_.tick_to_wire = Histogram(reserve_n);
  }
}

}  // namespace brindco
