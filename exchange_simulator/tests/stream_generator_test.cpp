// Verifies the generated stream meets the "standard stream" specification and is
// reproducible from a fixed seed.
#include <cstdint>

#include <exchange_simulator/stream_generator.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;
using namespace brindco::sim;

namespace {

std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
  h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
  return h;
}

// Run the generator, returning a checksum of the whole stream plus key stats.
std::uint64_t run(const StreamSpec& spec, Stats& out_stats, std::size_t& out_opps,
                  bool& books_valid) {
  StreamGenerator g(spec);
  std::uint64_t h = 1469598103934665603ULL;
  g.generate([&](const proto::MdMessage& m) {
    h = mix(h, static_cast<std::uint64_t>(m.channel.value));
    h = mix(h, m.seq.value);
    h = mix(h, static_cast<std::uint64_t>(m.instrument.value));
    h = mix(h, static_cast<std::uint64_t>(m.type));
    h = mix(h, static_cast<std::uint64_t>(m.side));
    h = mix(h, m.book_order.value);
    h = mix(h, static_cast<std::uint64_t>(m.price.paise));
    h = mix(h, static_cast<std::uint64_t>(m.qty.value));
    h = mix(h, static_cast<std::uint64_t>(m.exch_ts_ns));
  });
  out_stats = g.stats();
  out_opps = g.opportunities().size();
  books_valid = g.books_valid();
  return h;
}

}  // namespace

int main() {
  StreamSpec spec;  // defaults == the standard stream

  Stats s1{};
  std::size_t o1 = 0;
  bool valid1 = false;
  const std::uint64_t h1 = run(spec, s1, o1, valid1);

  // --- volume & pacing ---
  CHECK(s1.total == 1'000'000);
  CHECK(s1.first_ts == 0);
  CHECK(s1.burst_boundary_ts == 5'000'000'000LL);                       // 5 s
  CHECK(s1.last_ts > 29'900'000'000LL && s1.last_ts < 30'000'000'000LL);  // ~30 s

  // --- message mix (within +/- 1 percentage point) ---
  const double t = static_cast<double>(s1.total);
  const double add_pct = 100.0 * static_cast<double>(s1.adds) / t;
  const double can_pct = 100.0 * static_cast<double>(s1.cancels) / t;
  const double mod_pct = 100.0 * static_cast<double>(s1.modifies) / t;
  const double trd_pct = 100.0 * static_cast<double>(s1.trades) / t;
  CHECK(add_pct > 44.0 && add_pct < 46.0);
  CHECK(can_pct > 29.0 && can_pct < 31.0);
  CHECK(mod_pct > 19.0 && mod_pct < 21.0);
  CHECK(trd_pct > 4.0 && trd_pct < 6.0);
  CHECK(s1.adds + s1.cancels + s1.modifies + s1.trades == s1.total);

  // --- book depth >= 1000 per side on the stock during the burst ---
  CHECK(s1.max_stock_depth_bid >= 1000);
  CHECK(s1.max_stock_depth_ask >= 1000);

  // --- >= 1000 ground-truth arbitrage opportunities ---
  CHECK(o1 >= 1000);

  // --- books stayed internally consistent throughout ---
  CHECK(valid1);

  // --- reproducibility: same seed -> identical stream ---
  Stats s2{};
  std::size_t o2 = 0;
  bool valid2 = false;
  const std::uint64_t h2 = run(spec, s2, o2, valid2);
  CHECK(h1 == h2);
  CHECK(o1 == o2);
  CHECK(s1.total == s2.total);

  // --- a different seed -> a different stream ---
  StreamSpec spec3 = spec;
  spec3.seed = spec.seed + 1;
  Stats s3{};
  std::size_t o3 = 0;
  bool valid3 = false;
  const std::uint64_t h3 = run(spec3, s3, o3, valid3);
  CHECK(h3 != h1);
  CHECK(valid3);

  std::fprintf(stderr,
               "[stream] total=%zu  burst_boundary=%.1fs  last=%.5fs\n"
               "         mix: add=%.2f%% cancel=%.2f%% modify=%.2f%% trade=%.2f%%\n"
               "         stock depth in burst: bid=%zu ask=%zu  |  opportunities=%zu\n",
               s1.total, static_cast<double>(s1.burst_boundary_ts) / 1e9,
               static_cast<double>(s1.last_ts) / 1e9, add_pct, can_pct, mod_pct, trd_pct,
               s1.max_stock_depth_bid, s1.max_stock_depth_ask, o1);

  RETURN_TEST_RESULT();
}
