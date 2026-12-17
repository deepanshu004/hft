#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <pipeline/sequence.hpp>

namespace brindco::pipeline {

// Preallocated ring storage for one producer and several independent consumers that each see
// every entry (LMAX Disruptor multicast). This type holds only the storage and the producer's
// published cursor; it does NOT own the consumer cursors or the gating policy, because those
// belong to whoever wires the pipeline together (a consumer that lags must hold the producer
// back, and how hard the producer spins is a pipeline decision, not a container one).
//
// Protocol:
//   producer: claim seq = cursor()+1; AFTER ensuring min(consumer cursors) >= seq - N (so the
//             slot it is about to reuse has been read by everyone), write slot(seq), publish(seq).
//   consumer: read published = cursor(); process every slot(s) for s in (mine, published];
//             then store its own cursor = published (release) so the producer may advance.
//
// Capacity N must be a power of two. Element T must be trivially copyable (the ring is a plain
// preallocated buffer; entries are overwritten in place, never constructed/destructed per use).
template <class T, std::size_t N>
class MulticastRing {
  static_assert((N & (N - 1)) == 0 && N >= 2, "capacity must be a power of two >= 2");
  static_assert(std::is_trivially_copyable_v<T>, "ring element must be trivially copyable");

 public:
  T& slot(std::int64_t seq) { return buf_[static_cast<std::size_t>(seq) & kMask]; }
  const T& slot(std::int64_t seq) const { return buf_[static_cast<std::size_t>(seq) & kMask]; }

  std::int64_t cursor(std::memory_order o = std::memory_order_acquire) const {
    return cursor_.load(o);
  }
  void publish(std::int64_t seq) { cursor_.store(seq, std::memory_order_release); }

  static constexpr std::size_t capacity() { return N; }
  static constexpr std::int64_t size() { return static_cast<std::int64_t>(N); }

 private:
  static constexpr std::size_t kMask = N - 1;

  std::array<T, N> buf_{};
  Sequence cursor_{};  // last published sequence; -1 means nothing published yet
};

}  // namespace brindco::pipeline
