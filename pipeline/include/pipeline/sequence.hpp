#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace brindco::pipeline {

inline constexpr std::size_t kCacheLine = 64;

// A single monotonic cursor shared between threads, aligned to (and sized as) its own cache
// line so that a producer's cursor and a consumer's cursor can never land on the same line.
// False sharing there would silently serialize the very threads the Disruptor pipeline exists
// to decouple. Value -1 (kInitial) means "nothing published / consumed yet", so the first real
// sequence is 0 and a consumer that has done nothing is strictly behind it.
class alignas(kCacheLine) Sequence {
 public:
  static constexpr std::int64_t kInitial = -1;

  explicit Sequence(std::int64_t initial = kInitial) : value_(initial) {}

  Sequence(const Sequence&) = delete;
  Sequence& operator=(const Sequence&) = delete;

  std::int64_t load(std::memory_order o = std::memory_order_acquire) const {
    return value_.load(o);
  }
  void store(std::int64_t v, std::memory_order o = std::memory_order_release) {
    value_.store(v, o);
  }

 private:
  std::atomic<std::int64_t> value_;
  // alignas(kCacheLine) on the class already rounds sizeof up to a full line; no pad member
  // is needed (and none would survive -Wunused-private-field cleanly).
};

static_assert(sizeof(Sequence) == kCacheLine, "Sequence must occupy exactly one cache line");

}  // namespace brindco::pipeline
