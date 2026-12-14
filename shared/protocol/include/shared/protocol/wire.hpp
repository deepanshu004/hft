#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <type_traits>
#include <vector>

#include <shared/protocol/messages.hpp>

// Framed wire encoding for the networked driver (Driver 2). TCP is a byte stream, so each
// message is length-framed; a UDP datagram carries exactly one frame. Payloads are the
// trivially-copyable message structs copied raw — correct for one machine / loopback, which is
// all Driver 2 targets. (A production cross-host build would fix endianness here; the seam is
// deliberately isolated to this one header.)
namespace brindco::wire {

enum class Type : std::uint16_t {
  MarketData = 1,
  Order,
  Report,
  Query,
  QueryReply,
  SnapshotBegin,
  SnapshotOrder,
  SnapshotEnd,
  EndOfStream,
  Heartbeat,
};

// Frame layout: [u16 type][u32 payload_len][payload].
constexpr std::size_t kFrameHeader = 2 + 4;

template <class T>
inline void append_frame(std::vector<std::byte>& out, Type type, const T& msg) {
  static_assert(std::is_trivially_copyable_v<T>, "wire payloads must be trivially copyable");
  const std::uint16_t t = static_cast<std::uint16_t>(type);
  const std::uint32_t len = static_cast<std::uint32_t>(sizeof(T));
  const std::size_t base = out.size();
  out.resize(base + kFrameHeader + len);
  std::memcpy(out.data() + base, &t, 2);
  std::memcpy(out.data() + base + 2, &len, 4);
  std::memcpy(out.data() + base + 6, &msg, len);
}

inline void append_control(std::vector<std::byte>& out, Type type) {
  const std::uint16_t t = static_cast<std::uint16_t>(type);
  const std::uint32_t len = 0;
  const std::size_t base = out.size();
  out.resize(base + kFrameHeader);
  std::memcpy(out.data() + base, &t, 2);
  std::memcpy(out.data() + base + 2, &len, 4);
}

template <class T>
inline T read_payload(const std::byte* p, std::size_t len) {
  T msg{};
  if (len >= sizeof(T)) std::memcpy(&msg, p, sizeof(T));
  return msg;
}

// Accumulates bytes from a TCP stream and yields complete frames as they arrive.
class FrameParser {
 public:
  struct Frame {
    Type type{};
    std::vector<std::byte> payload;
  };

  void feed(const std::byte* data, std::size_t n) { buf_.insert(buf_.end(), data, data + n); }

  std::optional<Frame> next() {
    if (available() < kFrameHeader) {
      compact();
      return std::nullopt;
    }
    std::uint16_t t = 0;
    std::uint32_t len = 0;
    std::memcpy(&t, buf_.data() + head_, 2);
    std::memcpy(&len, buf_.data() + head_ + 2, 4);
    if (available() < kFrameHeader + len) {
      compact();
      return std::nullopt;
    }
    Frame f;
    f.type = static_cast<Type>(t);
    const auto start = buf_.begin() + static_cast<std::ptrdiff_t>(head_ + kFrameHeader);
    f.payload.assign(start, start + static_cast<std::ptrdiff_t>(len));
    head_ += kFrameHeader + len;
    return f;
  }

 private:
  std::size_t available() const { return buf_.size() - head_; }
  void compact() {
    if (head_ > 0) {
      buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(head_));
      head_ = 0;
    }
  }

  std::vector<std::byte> buf_;
  std::size_t head_ = 0;
};

}  // namespace brindco::wire
