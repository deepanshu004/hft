#include <journal/async_journal.hpp>

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace brindco {
namespace {

constexpr std::size_t kHeaderSize = 8 + 8 + 2 + 4;  // seq + ts + type + len

void write_all(int fd, const void* data, std::size_t n) {
  const auto* p = static_cast<const char*>(data);
  std::size_t left = n;
  while (left > 0) {
    const ssize_t w = ::write(fd, p, left);
    if (w < 0) {
      if (errno == EINTR) continue;
      throw std::runtime_error("async journal write failed");
    }
    left -= static_cast<std::size_t>(w);
    p += w;
  }
}

void write_record(int fd, const JournalRecord& rec) {
  std::array<std::byte, kHeaderSize> hdr{};
  const std::uint64_t seq = rec.seq;
  const std::int64_t ts = rec.timestamp_ns;
  const std::uint16_t type = rec.type;
  const std::uint32_t len = static_cast<std::uint32_t>(rec.payload.size());
  std::memcpy(hdr.data() + 0, &seq, 8);
  std::memcpy(hdr.data() + 8, &ts, 8);
  std::memcpy(hdr.data() + 16, &type, 2);
  std::memcpy(hdr.data() + 18, &len, 4);
  write_all(fd, hdr.data(), hdr.size());
  if (len > 0) write_all(fd, rec.payload.data(), len);
}

}  // namespace

AsyncJournal::AsyncJournal(std::string path) : path_(std::move(path)) {
  fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd_ < 0) throw std::runtime_error("cannot open journal: " + path_);
  thread_ = std::thread([this] { run(); });
}

AsyncJournal::~AsyncJournal() {
  {
    std::lock_guard<std::mutex> lk(m_);
    stop_ = true;
  }
  cv_work_.notify_one();
  if (thread_.joinable()) thread_.join();
  if (fd_ >= 0) ::close(fd_);
}

std::uint64_t AsyncJournal::append(const JournalRecord& rec) {
  std::uint64_t seq;
  {
    std::lock_guard<std::mutex> lk(m_);
    seq = ++next_seq_;
    pending_.emplace_back(seq, rec);
  }
  cv_work_.notify_one();
  return seq;
}

void AsyncJournal::wait_durable(std::uint64_t seq) {
  if (durable_seq_.load(std::memory_order_acquire) >= seq) return;
  std::unique_lock<std::mutex> lk(m_);
  cv_durable_.wait(lk, [&] { return durable_seq_.load(std::memory_order_acquire) >= seq; });
}

void AsyncJournal::run() {
  std::vector<std::pair<std::uint64_t, JournalRecord>> batch;
  for (;;) {
    {
      std::unique_lock<std::mutex> lk(m_);
      cv_work_.wait(lk, [&] { return !pending_.empty() || stop_; });
      if (pending_.empty() && stop_) break;
      while (!pending_.empty()) {
        batch.push_back(std::move(pending_.front()));
        pending_.pop_front();
      }
    }

    // Write the whole batch, then one fsync (group commit). I/O is done outside the lock.
    for (const auto& [seq, rec] : batch) write_record(fd_, rec);
    (void)::fsync(fd_);
    const std::uint64_t highest = batch.back().first;
    batch.clear();

    // Publish durability under the lock so a waiter can never miss the wakeup.
    {
      std::lock_guard<std::mutex> lk(m_);
      durable_seq_.store(highest, std::memory_order_release);
    }
    cv_durable_.notify_all();
  }
}

}  // namespace brindco
