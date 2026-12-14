#include <cstdint>

#include <shared/testing/check.hpp>
#include <telemetry/histogram.hpp>

using namespace brindco;

int main() {
  Histogram empty;
  CHECK(empty.count() == 0);
  CHECK(empty.percentile(50.0) == 0);
  CHECK(empty.max() == 0);

  Histogram h;
  for (std::uint64_t i = 0; i < 1000; ++i) h.record(i);  // 0..999
  CHECK(h.count() == 1000);
  CHECK(h.min() == 0);
  CHECK(h.max() == 999);

  // nearest-rank percentiles over 0..999
  CHECK(h.p50() >= 495 && h.p50() <= 505);
  CHECK(h.p99() >= 985 && h.p99() <= 995);
  CHECK(h.p999() >= 998);

  // mean of 0..999 is 499.5
  CHECK(h.mean() > 499.0 && h.mean() < 500.0);

  RETURN_TEST_RESULT();
}
