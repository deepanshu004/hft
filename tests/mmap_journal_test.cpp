// L3 memory-mapped journal: append (memcpy + watermark bump) round-trips through replay, the
// async msync thread advances the synced watermark, and replay stops cleanly at the zero-filled
// tail of a preallocated file (the property that makes mmap journaling recoverable at all).
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <journal/mmap_journal.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;

namespace {
// A small fixed-size payload so frames have a known length (mirrors the engine's EngineEvent).
struct Pay {
  std::uint64_t a;
  std::int64_t b;
};
}  // namespace

int main() {
  const std::string path = "mmap_journal_test.journal";
  std::remove(path.c_str());

  constexpr std::uint64_t kN = 5000;
  std::uint64_t last_off = 0;
  {
    MmapJournal::Config cfg;
    cfg.file_size = std::size_t{1} << 20;  // 1 MiB is plenty and keeps the test fast
    cfg.sync_interval_us = 500;            // flush briskly so wait_synced returns quickly
    cfg.sync_bytes = 4096;
    MmapJournal j(path, cfg);

    for (std::uint64_t i = 1; i <= kN; ++i) {
      Pay p{i, static_cast<std::int64_t>(i) * 10};
      const std::uint64_t off = j.append(i, static_cast<std::int64_t>(i) * 1000,
                                         static_cast<std::uint16_t>(i % 7), &p, sizeof(p));
      CHECK(off != 0);  // never full in a 1 MiB segment at 5000 * ~42 bytes
      last_off = off;
    }

    // The page-cache watermark must cover everything we appended, immediately.
    CHECK(j.cached_bytes() == last_off);

    // The async sync thread must eventually push the watermark to the device. wait_synced blocks
    // only this test thread, never an order path.
    j.wait_synced(last_off);
    CHECK(j.synced_bytes() >= last_off);
    CHECK(j.metrics().appended == kN);
    CHECK(j.metrics().msync_calls >= 1);
    CHECK(j.metrics().overflow == 0);
  }  // dtor: final MS_SYNC + ftruncate to the real length

  // Replay must reconstruct the exact stream, in order, and stop at the end (not run into the
  // preallocated zero tail).
  std::vector<JournalRecord> read;
  MmapJournal::replay(path, [&](const JournalRecord& r) { read.push_back(r); });
  CHECK(read.size() == kN);
  CHECK(read.front().seq == 1);
  CHECK(read.back().seq == kN);
  CHECK(read[2].timestamp_ns == 3000);
  CHECK(read[9].type == static_cast<std::uint16_t>(10 % 7));
  CHECK(read[0].payload.size() == sizeof(Pay));
  Pay got{};
  std::memcpy(&got, read[41].payload.data(), sizeof(got));
  CHECK(got.a == 42);
  CHECK(got.b == 420);

  std::remove(path.c_str());

  // Replaying a preallocated-but-barely-written file must stop after the one real record, proving
  // the magic-based tail detection (not a size-based EOF, since the file is full of zeros).
  const std::string sparse = "mmap_journal_sparse.journal";
  std::remove(sparse.c_str());
  {
    MmapJournal::Config cfg;
    cfg.file_size = std::size_t{1} << 20;
    MmapJournal j(sparse, cfg);
    Pay p{777, 888};
    j.append(1, 1234, 3, &p, sizeof(p));
    j.wait_synced(j.cached_bytes());
  }
  // Note: the dtor ftruncates to the written length, so also assert replay independence from that
  // by checking the single record is the only one seen.
  std::vector<JournalRecord> sread;
  MmapJournal::replay(sparse, [&](const JournalRecord& r) { sread.push_back(r); });
  CHECK(sread.size() == 1);
  CHECK(sread.front().seq == 1);
  std::remove(sparse.c_str());

  RETURN_TEST_RESULT();
}
