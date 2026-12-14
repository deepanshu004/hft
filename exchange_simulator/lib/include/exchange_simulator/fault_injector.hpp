#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

namespace brindco::sim {

// Configurable, seeded faults the simulator can apply to any message stream: drop,
// duplicate, reorder, and a contiguous disconnect gap. Deterministic given the seed, so
// fault scenarios are reproducible in tests.
struct FaultConfig {
  std::uint64_t seed = 1;
  double drop_prob = 0.0;      // per-message probability of being dropped
  double dup_prob = 0.0;       // per-message probability of being delivered twice
  double reorder_prob = 0.0;   // per-adjacent-pair probability of being swapped
  std::size_t disconnect_at = 0;   // index where a session drop begins (len 0 = disabled)
  std::size_t disconnect_len = 0;  // number of consecutive messages lost
};

template <class T>
class FaultInjector {
 public:
  struct Report {
    std::size_t in = 0;
    std::size_t out = 0;
    std::size_t dropped = 0;
    std::size_t duplicated = 0;
    std::size_t reordered = 0;
    std::size_t disconnected = 0;
  };

  explicit FaultInjector(FaultConfig cfg) : cfg_(cfg), rng_(cfg.seed) {}

  std::vector<T> apply(const std::vector<T>& in) {
    rng_.seed(cfg_.seed);
    rep_ = Report{};
    rep_.in = in.size();

    std::vector<T> out;
    out.reserve(in.size());

    const std::size_t disc_end =
        cfg_.disconnect_len ? cfg_.disconnect_at + cfg_.disconnect_len : 0;

    for (std::size_t i = 0; i < in.size(); ++i) {
      if (cfg_.disconnect_len && i >= cfg_.disconnect_at && i < disc_end) {
        ++rep_.disconnected;  // session dropped: never delivered
        continue;
      }
      if (cfg_.drop_prob > 0.0 && unit() < cfg_.drop_prob) {
        ++rep_.dropped;
        continue;
      }
      out.push_back(in[i]);
      if (cfg_.dup_prob > 0.0 && unit() < cfg_.dup_prob) {
        out.push_back(in[i]);
        ++rep_.duplicated;
      }
    }

    if (cfg_.reorder_prob > 0.0) {
      for (std::size_t i = 0; i + 1 < out.size(); ++i) {
        if (unit() < cfg_.reorder_prob) {
          std::swap(out[i], out[i + 1]);
          ++rep_.reordered;
        }
      }
    }

    rep_.out = out.size();
    return out;
  }

  const Report& report() const { return rep_; }

 private:
  double unit() {
    return static_cast<double>(rng_()) /
           static_cast<double>(std::numeric_limits<std::uint64_t>::max());
  }

  FaultConfig cfg_;
  std::mt19937_64 rng_;
  Report rep_{};
};

}  // namespace brindco::sim
