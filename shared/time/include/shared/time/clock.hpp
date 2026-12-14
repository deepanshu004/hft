#pragma once
#include <chrono>

#include <shared/types/timestamp.hpp>

namespace brindco {

// Time is a port. The engine never calls the OS clock directly — it takes a Clock&.
// That is what makes Driver 1 bit-reproducible (SimClock) while the networked apps use
// a real monotonic clock (RealClock).
class Clock {
 public:
  virtual ~Clock() = default;
  virtual Timestamp now() const = 0;
};

// Real monotonic clock for the networked apps and for latency measurement.
class RealClock final : public Clock {
 public:
  Timestamp now() const override {
    const auto d = std::chrono::steady_clock::now().time_since_epoch();
    return Timestamp{std::chrono::duration_cast<std::chrono::nanoseconds>(d).count()};
  }
};

// Logical clock driven by the simulation. Deterministic: time only moves when we move it.
class SimClock final : public Clock {
 public:
  explicit SimClock(Timestamp start = Timestamp{0}) : t_(start) {}

  Timestamp now() const override { return t_; }
  void set(Timestamp t) { t_ = t; }
  void advance(Duration d) { t_ = t_ + d; }

 private:
  Timestamp t_{};
};

}  // namespace brindco
