#include <cstdint>
#include <vector>

#include <exchange_simulator/fault_injector.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;
using namespace brindco::sim;

namespace {
std::vector<std::uint64_t> seq_vec(std::size_t n) {
  std::vector<std::uint64_t> v;
  v.reserve(n);
  for (std::uint64_t i = 0; i < n; ++i) v.push_back(i);
  return v;
}
}  // namespace

int main() {
  const auto in = seq_vec(1000);

  // No faults -> identity.
  {
    FaultInjector<std::uint64_t> fi(FaultConfig{});
    const auto out = fi.apply(in);
    CHECK(out == in);
  }

  // Drop ~50%.
  {
    FaultConfig c;
    c.seed = 7;
    c.drop_prob = 0.5;
    FaultInjector<std::uint64_t> fi(c);
    const auto out = fi.apply(in);
    CHECK(fi.report().dropped > 400 && fi.report().dropped < 600);
    CHECK(out.size() == in.size() - fi.report().dropped);
  }

  // Duplicate some.
  {
    FaultConfig c;
    c.seed = 7;
    c.dup_prob = 0.3;
    FaultInjector<std::uint64_t> fi(c);
    const auto out = fi.apply(in);
    CHECK(fi.report().duplicated > 0);
    CHECK(out.size() == in.size() + fi.report().duplicated);
  }

  // Disconnect gap [100, 150): those messages never arrive.
  {
    FaultConfig c;
    c.disconnect_at = 100;
    c.disconnect_len = 50;
    FaultInjector<std::uint64_t> fi(c);
    const auto out = fi.apply(in);
    CHECK(fi.report().disconnected == 50);
    CHECK(out.size() == 950);
    bool gap_clean = true;
    for (const auto v : out) {
      if (v >= 100 && v < 150) gap_clean = false;
    }
    CHECK(gap_clean);
  }

  // Reorder creates out-of-order pairs.
  {
    FaultConfig c;
    c.seed = 3;
    c.reorder_prob = 0.2;
    FaultInjector<std::uint64_t> fi(c);
    const auto out = fi.apply(in);
    CHECK(fi.report().reordered > 0);
    bool any_inversion = false;
    for (std::size_t i = 0; i + 1 < out.size(); ++i) {
      if (out[i] > out[i + 1]) any_inversion = true;
    }
    CHECK(any_inversion);
  }

  // Reproducible given the same seed.
  {
    FaultConfig c;
    c.seed = 42;
    c.drop_prob = 0.1;
    c.dup_prob = 0.1;
    c.reorder_prob = 0.1;
    FaultInjector<std::uint64_t> a(c);
    FaultInjector<std::uint64_t> b(c);
    CHECK(a.apply(in) == b.apply(in));
  }

  RETURN_TEST_RESULT();
}
