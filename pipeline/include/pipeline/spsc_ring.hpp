#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <pipeline/sequence.hpp>

namespace brindco::pipeline {

// Bounded, preallocated, lock-free single-producer / single-consumer queue. One writer thread
// calls try_push; one reader thread calls try_pop. After construction there is no allocation
// and no locking; the only cross-thread traffic is two cache-line-isolated cursors, and each
// thread keeps a private cache of the other's cursor so the common case touches no shared state
// at all. Capacity N must be a power of two (so index = seq & (N-1)). try_push returns false
// when the ring is full — the caller decides how to handle backpressure — and try_pop returns
// false when it is empty.
template <class T, std::size_t N>
class SpscRing {
  static_assert((N & (N - 1)) == 0 && N >= 2, "capacity must be a power of two >= 2");
  static_assert(std::is_trivially_copyable_v<T>, "ring element must be trivially copyable");

 public:
  bool try_push(const T& v) {
    const std::uint64_t head = head_.load(std::memory_order_relaxed);
    if (head - tail_cache_ >= N) {                       // may be full: refresh our view
      tail_cache_ = tail_.load(std::memory_order_acquire);
      if (head - tail_cache_ >= N) return false;         // genuinely full -> backpressure
    }
    buf_[head & kMask] = v;
    head_.store(head + 1, std::memory_order_release);    // publish the slot write
    return true;
  }

  bool try_pop(T& out) {
    const std::uint64_t tail = tail_.load(std::memory_order_relaxed);
    if (tail >= head_cache_) {                           // may be empty: refresh our view
      head_cache_ = head_.load(std::memory_order_acquire);
      if (tail >= head_cache_) return false;             // genuinely empty
    }
    out = buf_[tail & kMask];
    tail_.store(tail + 1, std::memory_order_release);    // free the slot
    return true;
  }

  // Producer and consumer may both be mid-flight, so this is an estimate — diagnostics only.
  std::size_t size_approx() const {
    return static_cast<std::size_t>(head_.load(std::memory_order_acquire) -
                                    tail_.load(std::memory_order_acquire));
  }
  static constexpr std::size_t capacity() { return N; }

 private:
  static constexpr std::uint64_t kMask = N - 1;

  std::array<T, N> buf_{};
  alignas(kCacheLine) std::atomic<std::uint64_t> head_{0};  // written only by the producer
  std::uint64_t tail_cache_{0};                             // producer's cached view of tail_
  alignas(kCacheLine) std::atomic<std::uint64_t> tail_{0};  // written only by the consumer
  std::uint64_t head_cache_{0};                             // consumer's cached view of head_
};

}  // namespace brindco::pipeline
