#pragma once
#include <functional>
#include <string>

#include <journal/journal.hpp>

namespace brindco {

// A synchronous file-backed journal. append() writes immediately; wait_durable() issues a
// full durability barrier (F_FULLFSYNC on macOS = flush to the platter). This is the
// correctness-first baseline: strongest durability, slowest. replay() reconstructs the record
// stream in order, which is how the engine rebuilds state on restart.
class FileJournal final : public Journal {
 public:
  explicit FileJournal(std::string path);
  ~FileJournal() override;

  FileJournal(const FileJournal&) = delete;
  FileJournal& operator=(const FileJournal&) = delete;

  std::uint64_t append(const JournalRecord& rec) override;
  void wait_durable(std::uint64_t seq) override;

  // Replay every record in the file, in write order.
  static void replay(const std::string& path,
                     const std::function<void(const JournalRecord&)>& fn);

 private:
  int fd_ = -1;
  std::uint64_t write_seq_ = 0;
  std::string path_;
};

}  // namespace brindco
