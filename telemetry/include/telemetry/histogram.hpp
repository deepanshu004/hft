#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace brindco {

// A simple recording histogram for latency analysis: stores every sample and computes
// exact percentiles on demand. Memory grows with the sample count, which is fine for the
// offline latency harness (a few million u64s). The hot path will get a bounded,
// allocation-free HDR-style histogram later; this one is for measurement, not production.
class Histogram {
 public:
  explicit Histogram(std::size_t reserve_n = 0) {
    if (reserve_n) samples_.reserve(reserve_n);
  }

  void record(std::uint64_t value) {
    samples_.push_back(value);
    dirty_ = true;
  }

  void clear() {
    samples_.clear();
    dirty_ = true;
  }

  std::size_t count() const { return samples_.size(); }

  std::uint64_t min() const {
    return samples_.empty() ? 0 : *std::min_element(samples_.begin(), samples_.end());
  }
  std::uint64_t max() const {
    return samples_.empty() ? 0 : *std::max_element(samples_.begin(), samples_.end());
  }
  double mean() const {
    if (samples_.empty()) return 0.0;
    long double sum = 0;
    for (auto v : samples_) sum += static_cast<long double>(v);
    return static_cast<double>(sum / static_cast<long double>(samples_.size()));
  }

  // p in [0, 100]. Nearest-rank method.
  std::uint64_t percentile(double p) {
    if (samples_.empty()) return 0;
    ensure_sorted();
    if (p <= 0.0) return sorted_.front();
    if (p >= 100.0) return sorted_.back();
    const double rank = (p / 100.0) * static_cast<double>(sorted_.size() - 1);
    std::size_t idx = static_cast<std::size_t>(rank + 0.5);
    if (idx >= sorted_.size()) idx = sorted_.size() - 1;
    return sorted_[idx];
  }

  std::uint64_t p50() { return percentile(50.0); }
  std::uint64_t p99() { return percentile(99.0); }
  std::uint64_t p999() { return percentile(99.9); }

 private:
  void ensure_sorted() {
    if (dirty_) {
      sorted_ = samples_;
      std::sort(sorted_.begin(), sorted_.end());
      dirty_ = false;
    }
  }

  std::vector<std::uint64_t> samples_;
  std::vector<std::uint64_t> sorted_;
  bool dirty_ = true;
};

}  // namespace brindco
