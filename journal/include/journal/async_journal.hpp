#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include <journal/journal.hpp>

namespace brindco {

// Group-commit journal (L1). append() only enqueues a record (no I/O on the hot path) and
// returns its durability sequence. A background thread drains the queue, writes the records,
// issues ONE fsync for the whole batch, and publishes how far durability has advanced;
// wait_durable() blocks until the barrier passes. Many records (e.g. both arbitrage legs, plus
// anything else pending) are made durable by a single fsync.
//
// Durability level: this uses fsync() (durable to the OS/device), not macOS F_FULLFSYNC
// (flush through the drive cache to the platter). That is a deliberate, documented trade:
// survives a process/OS crash, not necessarily a power loss. The write-ahead guarantee
// (durable-before-send) is preserved either way — only the strength of "durable" changes.
class AsyncJournal final : public Journal {
 public:
  explicit AsyncJournal(std::string path);
  ~AsyncJournal() override;

  AsyncJournal(const AsyncJournal&) = delete;
  AsyncJournal& operator=(const AsyncJournal&) = delete;

  std::uint64_t append(const JournalRecord& rec) override;
  void wait_durable(std::uint64_t seq) override;

 private:
  void run();

  int fd_ = -1;
  std::string path_;

  std::thread thread_;
  std::mutex m_;
  std::condition_variable cv_work_;
  std::condition_variable cv_durable_;
  std::deque<std::pair<std::uint64_t, JournalRecord>> pending_;
  std::uint64_t next_seq_ = 0;
  std::atomic<std::uint64_t> durable_seq_{0};
  bool stop_ = false;
};

}  // namespace brindco
