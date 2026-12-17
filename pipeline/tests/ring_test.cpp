// Phase A — lock-free primitive correctness for the L2 async output path.
//   * Sequence: padded to one cache line, stores/loads a monotonic cursor.
//   * SpscRing: single-producer/single-consumer; order-preserving, lossless, full/empty correct.
//   * MulticastRing: one producer, two independent consumers each see every entry in order,
//                    and the producer never laps a consumer (gating).
#include <atomic>
#include <cstdint>
#include <thread>

#include <pipeline/multicast_ring.hpp>
#include <pipeline/sequence.hpp>
#include <pipeline/spsc_ring.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;
using namespace brindco::pipeline;

namespace {

void test_sequence() {
  Sequence s;
  CHECK(s.load() == Sequence::kInitial);
  s.store(42);
  CHECK(s.load() == 42);
  CHECK(sizeof(Sequence) == kCacheLine);
  CHECK(alignof(Sequence) == kCacheLine);
}

void test_spsc_single_thread() {
  SpscRing<int, 4> r;
  CHECK(r.capacity() == std::size_t{4});
  int out = 0;
  CHECK(!r.try_pop(out));  // empty
  CHECK(r.try_push(1));
  CHECK(r.try_push(2));
  CHECK(r.try_push(3));
  CHECK(r.try_push(4));
  CHECK(!r.try_push(5));  // full -> backpressure signalled
  CHECK(r.try_pop(out) && out == 1);
  CHECK(r.try_push(5));  // room again
  CHECK(r.try_pop(out) && out == 2);
  CHECK(r.try_pop(out) && out == 3);
  CHECK(r.try_pop(out) && out == 4);
  CHECK(r.try_pop(out) && out == 5);
  CHECK(!r.try_pop(out));  // empty again

  // Wraparound stress, single thread: many laps through an 8-slot ring, strict FIFO order.
  SpscRing<std::uint64_t, 8> w;
  std::uint64_t expect = 0, next = 0;
  for (int iter = 0; iter < 20000; ++iter) {
    while (next < expect + 6 && w.try_push(next)) ++next;
    std::uint64_t v = 0;
    while (w.try_pop(v)) {
      CHECK(v == expect);
      ++expect;
    }
  }
  CHECK(expect == next);
}

void test_spsc_threaded() {
  constexpr std::uint64_t kN = 2'000'000;
  SpscRing<std::uint64_t, 1024> r;
  std::atomic<bool> bad{false};

  std::thread consumer([&] {
    std::uint64_t expect = 0, v = 0;
    while (expect < kN) {
      if (r.try_pop(v)) {
        if (v != expect) bad.store(true, std::memory_order_relaxed);
        ++expect;
      }
    }
  });

  for (std::uint64_t i = 0; i < kN;) {
    if (r.try_push(i)) ++i;  // spin on backpressure
  }
  consumer.join();
  CHECK(!bad.load());
}

// One producer, two consumers, each must observe every value in order; the producer must never
// overwrite a slot a consumer has not read (gating on the slower of the two cursors).
void test_multicast_threaded() {
  constexpr std::uint64_t kN = 1'000'000;
  constexpr std::int64_t kCap = 1024;
  MulticastRing<std::uint64_t, static_cast<std::size_t>(kCap)> ring;
  Sequence c0, c1;
  std::atomic<bool> bad{false};

  const auto consume = [&](Sequence& mine) {
    std::int64_t seq = -1;
    while (seq + 1 < static_cast<std::int64_t>(kN)) {
      const std::int64_t avail = ring.cursor();
      while (seq < avail) {
        ++seq;
        if (ring.slot(seq) != static_cast<std::uint64_t>(seq)) {
          bad.store(true, std::memory_order_relaxed);
        }
      }
      mine.store(seq);  // let the producer advance past what we have consumed
    }
  };

  std::thread t0([&] { consume(c0); });
  std::thread t1([&] { consume(c1); });

  for (std::int64_t seq = 0; seq < static_cast<std::int64_t>(kN); ++seq) {
    // Gate: do not reuse a slot until BOTH consumers have passed the entry it last held.
    while (seq - kCap > c0.load() || seq - kCap > c1.load()) { /* spin */ }
    ring.slot(seq) = static_cast<std::uint64_t>(seq);
    ring.publish(seq);
  }

  t0.join();
  t1.join();
  CHECK(!bad.load());
  CHECK(c0.load() == static_cast<std::int64_t>(kN) - 1);
  CHECK(c1.load() == static_cast<std::int64_t>(kN) - 1);
}

}  // namespace

int main() {
  test_sequence();
  test_spsc_single_thread();
  test_spsc_threaded();
  test_multicast_threaded();
  RETURN_TEST_RESULT();
}
