#pragma once
#include <functional>
#include <string>

#include <journal/journal.hpp>

namespace brindco {

// A file-backed append-only journal. Records are length-framed; sync() issues a real
// durability barrier (F_FULLFSYNC on macOS, fsync elsewhere). replay() reconstructs the
// record stream in order, which is how the engine rebuilds state on restart.
class FileJournal final : public Journal {
 public:
  explicit FileJournal(std::string path);
  ~FileJournal() override;

  FileJournal(const FileJournal&) = delete;
  FileJournal& operator=(const FileJournal&) = delete;

  void append(const JournalRecord& rec) override;
  void sync() override;

  // Replay every record in the file, in write order.
  static void replay(const std::string& path,
                     const std::function<void(const JournalRecord&)>& fn);

 private:
  int fd_ = -1;
  std::string path_;
};

}  // namespace brindco
