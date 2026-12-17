#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

#include <journal/journal.hpp>

namespace brindco {

// L3 — memory-mapped journal.
//
// The file is preallocated (so the kernel never has to extend it on the hot path) and mapped
// MAP_SHARED. append() is a memcpy of the frame into the mapped region plus an atomic bump of a
// write watermark: no write()/fsync syscall, no lock, no allocation — target ~100 ns. The data
// is in the OS page cache the instant memcpy returns, so it already survives a *process* crash;
// the kernel will flush those dirty pages even if we die.
//
// Durability to the *device* (surviving power loss) is handed to a background thread that calls
// msync() in batches (every few ms, or once enough bytes have accumulated) and publishes a
// second watermark, synced_bytes(). That thread never sits on the order path. The gap between
// the two watermarks is the power-loss window L3 accepts and that exchange reconciliation closes
// (see trading_system/reconciliation.hpp). This is a weaker durability contract than the
// fsync-before-send of FileJournal/AsyncJournal — deliberately, in exchange for the latency.
//
// Single-writer: exactly one thread (the engine) calls append(). The sync thread and any reader
// of the watermarks run concurrently and only read.
class MmapJournal {
 public:
  struct Config {
    std::size_t file_size = std::size_t{1} << 30;  // 1 GiB preallocated by default
    std::uint32_t sync_interval_us = 2000;         // flush at least this often (few ms)
    std::size_t sync_bytes = 1u << 20;             // ...or once this many unsynced bytes pile up
    bool sync_blocking = false;                    // msync MS_SYNC (true) vs MS_ASYNC (false)
    int affinity_cpu = -1;                         // best-effort pin for the sync thread (-1 = none)
  };

  struct Metrics {
    std::uint64_t appended = 0;     // records written
    std::uint64_t msync_calls = 0;  // batched flushes issued
    std::uint64_t overflow = 0;     // appends refused because the segment was full
  };

  MmapJournal(std::string path, Config cfg);
  explicit MmapJournal(std::string path) : MmapJournal(std::move(path), Config{}) {}
  ~MmapJournal();

  MmapJournal(const MmapJournal&) = delete;
  MmapJournal& operator=(const MmapJournal&) = delete;

  // Hot path (engine thread only). Copies [magic|header|payload] into the map and bumps the
  // page-cache watermark. Returns the byte offset of the END of this record (its durability
  // position): the record is page-cache durable once synced_bytes() >= this value it is on the
  // device. Returns 0 if the segment is full (never in normal operation).
  std::uint64_t append(std::uint64_t seq, std::int64_t timestamp_ns, std::uint16_t type,
                       const void* payload, std::uint32_t payload_len);

  // Bytes guaranteed to be in the page cache (survive a process crash). Monotonic.
  std::uint64_t cached_bytes() const { return cache_watermark_.load(std::memory_order_acquire); }
  // Bytes the sync thread has pushed to the device via msync (survive power loss). Monotonic.
  std::uint64_t synced_bytes() const { return synced_watermark_.load(std::memory_order_acquire); }

  // Block until everything appended up to `byte_off` has been msync'd to the device. Used only by
  // rare, safety-critical callers (e.g. the kill switch) — never on the order path.
  void wait_synced(std::uint64_t byte_off);

  const Metrics& metrics() const { return metrics_; }

  // Replay every intact frame in the file, in write order, stopping at the zero-filled tail or a
  // torn final record. Mirrors FileJournal::replay so the engine's apply path is identical.
  static void replay(const std::string& path,
                     const std::function<void(const JournalRecord&)>& fn);

 private:
  void sync_run();

  Config cfg_;
  std::string path_;
  int fd_ = -1;
  std::byte* base_ = nullptr;   // start of the mapping
  std::size_t size_ = 0;        // mapping length (== file_size)

  std::size_t write_off_ = 0;   // next free byte; ENGINE THREAD ONLY (no atomic needed)
  alignas(64) std::atomic<std::uint64_t> cache_watermark_{0};   // published after each memcpy
  alignas(64) std::atomic<std::uint64_t> synced_watermark_{0};  // published by the sync thread

  std::thread sync_thread_;
  std::atomic<bool> stop_{false};
  Metrics metrics_;
};

}  // namespace brindco
