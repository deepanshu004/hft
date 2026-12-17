#pragma once
#include <atomic>
#include <cstdint>
#include <thread>

namespace brindco::pipeline {

// A single spin-hint instruction: tells the core we are busy-waiting so it can save power and
// (on SMT) yield pipeline resources to the other thread, without giving up the CPU. Portable
// across the arm64 we run on and x86.
inline void cpu_relax() {
#if defined(__aarch64__) || defined(__arm64__)
  asm volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(__i386__)
  asm volatile("pause" ::: "memory");
#else
  std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

// Busy-poll wait for a latency-critical consumer: it SPINS (never sleeps), because a journal or
// sender thread that naps would add its nap to the latency of the next order that arrives in a
// quiet period. "Eliminate unnecessary thread wake-ups" — there is no condition variable and no
// kernel wake on the hot path; the thread stays hot on its core. To stay a good citizen if the
// machine is oversubscribed it yields roughly once every 1024 spins, but it never blocks. This
// is the standard HFT trade: a dedicated (ideally pinned) core for the lowest, most predictable
// latency. Use a condition-variable queue instead where throughput, not latency, is the goal.
class SpinWait {
 public:
  void pause() {
    cpu_relax();
    if ((++count_ & 0x3FFu) == 0) std::this_thread::yield();  // ~every 1024 spins, be polite
  }
  void reset() { count_ = 0; }  // call after making progress

 private:
  std::uint32_t count_ = 0;
};

}  // namespace brindco::pipeline
