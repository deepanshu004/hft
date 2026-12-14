// Proves the append-only journal round-trips: append + sync, then replay reconstructs the
// exact record stream in order. This is the foundation of "rebuild state from the log alone".
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <journal/async_journal.hpp>
#include <journal/file_journal.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;

int main() {
  const std::string path = "journal_test.journal";
  std::remove(path.c_str());

  {
    FileJournal j(path);
    std::uint64_t last_seq = 0;
    for (std::uint64_t i = 1; i <= 5; ++i) {
      JournalRecord r;
      r.seq = i;
      r.timestamp_ns = static_cast<std::int64_t>(i * 1000);
      r.type = static_cast<std::uint16_t>(i % 3);
      const std::string pl = "payload-" + std::to_string(i);
      r.payload.assign(reinterpret_cast<const std::byte*>(pl.data()),
                       reinterpret_cast<const std::byte*>(pl.data()) + pl.size());
      last_seq = j.append(r);
    }
    j.wait_durable(last_seq);
  }

  std::vector<JournalRecord> read;
  FileJournal::replay(path, [&](const JournalRecord& r) { read.push_back(r); });

  CHECK(read.size() == 5);
  CHECK(read.front().seq == 1);
  CHECK(read.back().seq == 5);
  CHECK(read[2].timestamp_ns == 3000);
  CHECK(read[2].type == 0);  // 3 % 3

  const std::string pl3(reinterpret_cast<const char*>(read[2].payload.data()),
                        read[2].payload.size());
  CHECK(pl3 == "payload-3");
  std::remove(path.c_str());

  // --- AsyncJournal (group commit): append + wait_durable, then replay round-trips ---
  const std::string apath = "journal_test_async.journal";
  std::remove(apath.c_str());
  {
    AsyncJournal aj(apath);
    std::uint64_t seq = 0;
    for (std::uint64_t i = 1; i <= 100; ++i) {
      JournalRecord r;
      r.seq = i;
      r.timestamp_ns = static_cast<std::int64_t>(i);
      r.type = 1;
      seq = aj.append(r);
    }
    aj.wait_durable(seq);  // everything up to the last append is now on disk
  }
  std::vector<JournalRecord> aread;
  FileJournal::replay(apath, [&](const JournalRecord& r) { aread.push_back(r); });
  CHECK(aread.size() == 100);
  CHECK(aread.front().seq == 1);
  CHECK(aread.back().seq == 100);
  std::remove(apath.c_str());

  RETURN_TEST_RESULT();
}
