#include <journal/file_journal.hpp>

#include <fcntl.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace brindco {
namespace {

// Record framing on disk:  [u64 seq][i64 timestamp_ns][u16 type][u32 payload_len][payload]
constexpr std::size_t kHeaderSize = 8 + 8 + 2 + 4;

void write_all(int fd, const void* data, std::size_t n) {
  const auto* p = static_cast<const char*>(data);
  std::size_t left = n;
  while (left > 0) {
    const ssize_t w = ::write(fd, p, left);
    if (w < 0) {
      if (errno == EINTR) continue;
      throw std::runtime_error("journal write failed");
    }
    left -= static_cast<std::size_t>(w);
    p += w;
  }
}

// Returns false on a clean EOF at a record boundary.
bool read_all(int fd, void* data, std::size_t n) {
  auto* p = static_cast<char*>(data);
  std::size_t left = n;
  while (left > 0) {
    const ssize_t r = ::read(fd, p, left);
    if (r == 0) return false;  // EOF
    if (r < 0) {
      if (errno == EINTR) continue;
      throw std::runtime_error("journal read failed");
    }
    left -= static_cast<std::size_t>(r);
    p += r;
  }
  return true;
}

}  // namespace

FileJournal::FileJournal(std::string path) : path_(std::move(path)) {
  fd_ = ::open(path_.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
  if (fd_ < 0) throw std::runtime_error("cannot open journal: " + path_);
}

FileJournal::~FileJournal() {
  if (fd_ >= 0) ::close(fd_);
}

std::uint64_t FileJournal::append(const JournalRecord& rec) {
  std::array<std::byte, kHeaderSize> hdr{};
  const std::uint64_t seq = rec.seq;
  const std::int64_t ts = rec.timestamp_ns;
  const std::uint16_t type = rec.type;
  const std::uint32_t len = static_cast<std::uint32_t>(rec.payload.size());

  std::memcpy(hdr.data() + 0, &seq, 8);
  std::memcpy(hdr.data() + 8, &ts, 8);
  std::memcpy(hdr.data() + 16, &type, 2);
  std::memcpy(hdr.data() + 18, &len, 4);

  write_all(fd_, hdr.data(), hdr.size());
  if (len > 0) write_all(fd_, rec.payload.data(), len);
  return ++write_seq_;
}

void FileJournal::wait_durable(std::uint64_t /*seq*/) {
  // Synchronous: a single barrier makes everything written so far durable.
#ifdef F_FULLFSYNC
  (void)::fcntl(fd_, F_FULLFSYNC);  // flush to the platter (survives power loss)
#else
  (void)::fsync(fd_);
#endif
}

void FileJournal::replay(const std::string& path,
                         const std::function<void(const JournalRecord&)>& fn) {
  const int fd = ::open(path.c_str(), O_RDONLY);
  if (fd < 0) throw std::runtime_error("cannot open journal for replay: " + path);

  try {
    for (;;) {
      std::array<std::byte, kHeaderSize> hdr{};
      if (!read_all(fd, hdr.data(), hdr.size())) break;  // clean EOF

      JournalRecord rec;
      std::uint32_t len = 0;
      std::memcpy(&rec.seq, hdr.data() + 0, 8);
      std::memcpy(&rec.timestamp_ns, hdr.data() + 8, 8);
      std::memcpy(&rec.type, hdr.data() + 16, 2);
      std::memcpy(&len, hdr.data() + 18, 4);

      rec.payload.resize(len);
      if (len > 0 && !read_all(fd, rec.payload.data(), len)) {
        throw std::runtime_error("truncated journal record");
      }
      fn(rec);
    }
  } catch (...) {
    ::close(fd);
    throw;
  }
  ::close(fd);
}

}  // namespace brindco
