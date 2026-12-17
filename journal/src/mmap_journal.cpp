#include <journal/mmap_journal.hpp>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstring>
#include <stdexcept>
#include <thread>

#include <journal/record_io.hpp>

#if defined(__APPLE__)
#include <mach/thread_act.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace brindco {
namespace {

// Reserve `size` bytes of real disk blocks so the hot-path memcpy never triggers the kernel to
// extend the file. Linux and macOS spell this differently; neither call is on the order path.
void preallocate(int fd, std::size_t size) {
#if defined(__APPLE__)
  fstore_t st{};
  st.fst_flags = F_ALLOCATECONTIG;   // prefer one contiguous extent
  st.fst_posmode = F_PEOFPOSMODE;    // ...measured from the physical end of file
  st.fst_offset = 0;
  st.fst_length = static_cast<off_t>(size);
  st.fst_bytesalloc = 0;
  if (::fcntl(fd, F_PREALLOCATE, &st) == -1) {
    st.fst_flags = F_ALLOCATEALL;    // fall back: allow several extents
    (void)::fcntl(fd, F_PREALLOCATE, &st);  // best effort; ftruncate below still backs the map
  }
#elif defined(__linux__)
  (void)::posix_fallocate(fd, 0, static_cast<off_t>(size));
#endif
  if (::ftruncate(fd, static_cast<off_t>(size)) != 0)
    throw std::runtime_error("mmap journal: ftruncate failed");
}

// Best-effort pin. Real pinning is a Linux pthread_setaffinity_np; macOS only takes an affinity
// *hint* (THREAD_AFFINITY_POLICY) that the scheduler may ignore. We ask and move on — pinning
// only sharpens tail latency, it is never required for correctness.
void try_pin(int cpu) {
  if (cpu < 0) return;
#if defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(static_cast<unsigned>(cpu), &set);
  (void)::pthread_setaffinity_np(::pthread_self(), sizeof(set), &set);
#elif defined(__APPLE__)
  thread_affinity_policy_data_t pol{cpu + 1};  // nonzero tag = affinity group hint
  (void)thread_policy_set(::pthread_mach_thread_np(::pthread_self()), THREAD_AFFINITY_POLICY,
                          reinterpret_cast<thread_policy_t>(&pol), THREAD_AFFINITY_POLICY_COUNT);
#else
  (void)cpu;
#endif
}

std::size_t page_size() {
  const long ps = ::sysconf(_SC_PAGESIZE);
  return ps > 0 ? static_cast<std::size_t>(ps) : 4096;
}

}  // namespace

MmapJournal::MmapJournal(std::string path, Config cfg) : cfg_(cfg), path_(std::move(path)) {
  fd_ = ::open(path_.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (fd_ < 0) throw std::runtime_error("mmap journal: cannot open " + path_);
  preallocate(fd_, cfg_.file_size);
  size_ = cfg_.file_size;

  base_ = static_cast<std::byte*>(
      ::mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0));
  if (base_ == MAP_FAILED) {
    ::close(fd_);
    throw std::runtime_error("mmap journal: mmap failed");
  }
  // Ask the kernel to make the mapping resident so early appends don't pay page faults. On Linux
  // MAP_POPULATE would prefault at map time; madvise is the portable nudge both kernels accept.
  (void)::madvise(base_, size_, MADV_WILLNEED);

  sync_thread_ = std::thread([this] { sync_run(); });
}

MmapJournal::~MmapJournal() {
  stop_.store(true, std::memory_order_release);
  if (sync_thread_.joinable()) sync_thread_.join();
  if (base_ != nullptr && base_ != MAP_FAILED) {
    // Final durability barrier: flush whatever the last batch missed, then unmap.
    (void)::msync(base_, write_off_, MS_SYNC);
    ::munmap(base_, size_);
  }
  if (fd_ >= 0) {
    // Trim the file to the bytes actually written, so an offline reader sees the real log length
    // (replay itself stops at the magic, so this is a convenience, not a correctness requirement).
    (void)::ftruncate(fd_, static_cast<off_t>(write_off_));
    ::close(fd_);
  }
}

std::uint64_t MmapJournal::append(std::uint64_t seq, std::int64_t timestamp_ns, std::uint16_t type,
                                  const void* payload, std::uint32_t payload_len) {
  const std::size_t need = kMmapFrameHeaderSize + payload_len;
  const std::size_t off = write_off_;
  if (off + need > size_) {  // segment full — a production WAL would roll to a new segment here
    ++metrics_.overflow;
    return 0;
  }

  std::byte* p = base_ + off;
  std::memcpy(p, &kMmapRecordMagic, 4);
  const auto hdr = encode_journal_header(seq, timestamp_ns, type, payload_len);
  std::memcpy(p + 4, hdr.data(), hdr.size());
  if (payload_len > 0) std::memcpy(p + kMmapFrameHeaderSize, payload, payload_len);

  const std::size_t new_off = off + need;
  write_off_ = new_off;
  ++metrics_.appended;
  cache_watermark_.store(new_off, std::memory_order_release);  // now page-cache durable
  return new_off;
}

void MmapJournal::wait_synced(std::uint64_t byte_off) {
  using namespace std::chrono_literals;
  while (synced_watermark_.load(std::memory_order_acquire) < byte_off) std::this_thread::sleep_for(50us);
}

void MmapJournal::sync_run() {
  try_pin(cfg_.affinity_cpu);
  const std::size_t ps = page_size();
  const auto interval = std::chrono::microseconds(cfg_.sync_interval_us);
  std::size_t last = 0;
  auto last_sync = std::chrono::steady_clock::now();

  for (;;) {
    const std::size_t target = cache_watermark_.load(std::memory_order_acquire);
    const bool enough_bytes = target - last >= cfg_.sync_bytes;
    const bool enough_time = std::chrono::steady_clock::now() - last_sync >= interval;

    if (target > last && (enough_bytes || enough_time)) {
      // msync requires a page-aligned start; flush from the page containing `last` through target.
      const std::size_t start = last & ~(ps - 1);
      (void)::msync(base_ + start, target - start, cfg_.sync_blocking ? MS_SYNC : MS_ASYNC);
      last = target;
      synced_watermark_.store(target, std::memory_order_release);
      ++metrics_.msync_calls;
      last_sync = std::chrono::steady_clock::now();
      continue;
    }

    if (stop_.load(std::memory_order_acquire) && target <= last) break;
    // Durability is latency-insensitive: a short nap keeps this thread off a busy core without
    // ever touching the order path. (Busy-pinning here would burn a core for no latency gain.)
    std::this_thread::sleep_for(std::chrono::microseconds(cfg_.sync_interval_us / 4 + 1));
  }
}

void MmapJournal::replay(const std::string& path,
                         const std::function<void(const JournalRecord&)>& fn) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) throw std::runtime_error("mmap journal: cannot open for replay: " + path);

  struct stat st{};
  if (::fstat(fd, &st) != 0 || st.st_size <= 0) {
    ::close(fd);
    return;  // empty or unstat-able: nothing to replay
  }
  const std::size_t fsize = static_cast<std::size_t>(st.st_size);
  std::byte* map = static_cast<std::byte*>(::mmap(nullptr, fsize, PROT_READ, MAP_PRIVATE, fd, 0));
  ::close(fd);
  if (map == MAP_FAILED) throw std::runtime_error("mmap journal: replay mmap failed");

  std::size_t off = 0;
  while (off + kMmapFrameHeaderSize <= fsize) {
    std::uint32_t magic = 0;
    std::memcpy(&magic, map + off, 4);
    if (magic != kMmapRecordMagic) break;  // zero-filled tail, or a torn frame: end of log

    JournalRecord rec;
    std::uint32_t len = 0;
    std::memcpy(&rec.seq, map + off + 4, 8);
    std::memcpy(&rec.timestamp_ns, map + off + 12, 8);
    std::memcpy(&rec.type, map + off + 20, 2);
    std::memcpy(&len, map + off + 22, 4);

    if (off + kMmapFrameHeaderSize + len > fsize) break;  // torn final record
    rec.payload.resize(len);
    if (len > 0) std::memcpy(rec.payload.data(), map + off + kMmapFrameHeaderSize, len);
    fn(rec);
    off += kMmapFrameHeaderSize + len;
  }
  ::munmap(map, fsize);
}

}  // namespace brindco
