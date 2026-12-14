#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include <sys/types.h>

// Minimal blocking POSIX socket wrappers (loopback use) for Driver 2. Deliberately small:
// UDP for the market-data feed (lossy datagrams), TCP for the order session and the
// query/recovery channel. All timeouts are in milliseconds.
namespace brindco::net {

// --- UDP ---------------------------------------------------------------------
class UdpSender {
 public:
  UdpSender(const std::string& host, std::uint16_t port);
  ~UdpSender();
  UdpSender(const UdpSender&) = delete;
  UdpSender& operator=(const UdpSender&) = delete;
  bool send(const std::byte* data, std::size_t n);

 private:
  int fd_ = -1;
  // sockaddr_in stored opaquely to keep this header free of <netinet/in.h>.
  alignas(8) unsigned char dest_[16] = {};
};

class UdpReceiver {
 public:
  explicit UdpReceiver(std::uint16_t port);
  ~UdpReceiver();
  UdpReceiver(const UdpReceiver&) = delete;
  UdpReceiver& operator=(const UdpReceiver&) = delete;
  // >0 bytes received, 0 on timeout, -1 on error.
  ssize_t recv(std::byte* buf, std::size_t cap, int timeout_ms);

 private:
  int fd_ = -1;
};

// --- TCP ---------------------------------------------------------------------
class TcpConn {
 public:
  TcpConn() = default;
  explicit TcpConn(int fd) : fd_(fd) {}
  ~TcpConn();
  TcpConn(TcpConn&& o) noexcept : fd_(o.fd_) { o.fd_ = -1; }
  TcpConn& operator=(TcpConn&& o) noexcept;
  TcpConn(const TcpConn&) = delete;
  TcpConn& operator=(const TcpConn&) = delete;

  static TcpConn connect(const std::string& host, std::uint16_t port);

  bool valid() const { return fd_ >= 0; }
  bool send_all(const std::byte* data, std::size_t n);
  // >0 bytes, 0 on timeout, -1 on close/error.
  ssize_t recv_some(std::byte* buf, std::size_t cap, int timeout_ms);
  void close();
  int fd() const { return fd_; }

 private:
  int fd_ = -1;
};

class TcpListener {
 public:
  explicit TcpListener(std::uint16_t port);
  ~TcpListener();
  TcpListener(const TcpListener&) = delete;
  TcpListener& operator=(const TcpListener&) = delete;
  // Accept a connection, or return an invalid TcpConn on timeout.
  TcpConn accept(int timeout_ms);

 private:
  int fd_ = -1;
};

}  // namespace brindco::net
