#include <net/net.hpp>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>

namespace brindco::net {
namespace {

void set_reuseaddr(int fd) {
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
}

// Wait until fd is readable (events=POLLIN) or writable (POLLOUT). Returns 1 ready, 0 timeout,
// -1 error.
int wait_ready(int fd, short events, int timeout_ms) {
  pollfd p{};
  p.fd = fd;
  p.events = events;
  for (;;) {
    const int rc = ::poll(&p, 1, timeout_ms);
    if (rc < 0 && errno == EINTR) continue;
    return rc;
  }
}

sockaddr_in make_addr(const std::string& host, std::uint16_t port) {
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  if (::inet_pton(AF_INET, host.c_str(), &a.sin_addr) != 1) {
    throw std::runtime_error("bad host: " + host);
  }
  return a;
}

}  // namespace

// --- UdpSender ---------------------------------------------------------------
UdpSender::UdpSender(const std::string& host, std::uint16_t port) {
  fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd_ < 0) throw std::runtime_error("udp socket");
  const sockaddr_in a = make_addr(host, port);
  std::memcpy(dest_, &a, sizeof(a));
}
UdpSender::~UdpSender() {
  if (fd_ >= 0) ::close(fd_);
}
bool UdpSender::send(const std::byte* data, std::size_t n) {
  sockaddr_in a{};
  std::memcpy(&a, dest_, sizeof(a));
  const ssize_t w = ::sendto(fd_, data, n, 0, reinterpret_cast<sockaddr*>(&a), sizeof(a));
  return w == static_cast<ssize_t>(n);
}

// --- UdpReceiver -------------------------------------------------------------
UdpReceiver::UdpReceiver(std::uint16_t port) {
  fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd_ < 0) throw std::runtime_error("udp socket");
  set_reuseaddr(fd_);
  int rcvbuf = 8 * 1024 * 1024;  // large buffer so bursts are not lost to overflow
  ::setsockopt(fd_, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof(a)) < 0) {
    ::close(fd_);
    fd_ = -1;
    throw std::runtime_error("udp bind");
  }
}
UdpReceiver::~UdpReceiver() {
  if (fd_ >= 0) ::close(fd_);
}
ssize_t UdpReceiver::recv(std::byte* buf, std::size_t cap, int timeout_ms) {
  const int rc = wait_ready(fd_, POLLIN, timeout_ms);
  if (rc <= 0) return rc;  // 0 timeout, -1 error
  for (;;) {
    const ssize_t n = ::recv(fd_, buf, cap, 0);
    if (n < 0 && errno == EINTR) continue;
    return n;
  }
}

// --- TcpConn -----------------------------------------------------------------
TcpConn::~TcpConn() { close(); }
TcpConn& TcpConn::operator=(TcpConn&& o) noexcept {
  if (this != &o) {
    close();
    fd_ = o.fd_;
    o.fd_ = -1;
  }
  return *this;
}
void TcpConn::close() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}
TcpConn TcpConn::connect(const std::string& host, std::uint16_t port) {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) return TcpConn{};
  sockaddr_in a = make_addr(host, port);
  if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) < 0) {
    ::close(fd);
    return TcpConn{};
  }
  int one = 1;
  ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
  return TcpConn{fd};
}
bool TcpConn::send_all(const std::byte* data, std::size_t n) {
  std::size_t off = 0;
  while (off < n) {
    const ssize_t w = ::send(fd_, data + off, n - off, 0);
    if (w < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    off += static_cast<std::size_t>(w);
  }
  return true;
}
ssize_t TcpConn::recv_some(std::byte* buf, std::size_t cap, int timeout_ms) {
  const int rc = wait_ready(fd_, POLLIN, timeout_ms);
  if (rc <= 0) return rc;
  for (;;) {
    const ssize_t n = ::recv(fd_, buf, cap, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n == 0) return -1;  // peer closed
    return n;
  }
}

// --- TcpListener -------------------------------------------------------------
TcpListener::TcpListener(std::uint16_t port) {
  fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd_ < 0) throw std::runtime_error("tcp socket");
  set_reuseaddr(fd_);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof(a)) < 0) {
    ::close(fd_);
    fd_ = -1;
    throw std::runtime_error("tcp bind");
  }
  if (::listen(fd_, 8) < 0) {
    ::close(fd_);
    fd_ = -1;
    throw std::runtime_error("tcp listen");
  }
}
TcpListener::~TcpListener() {
  if (fd_ >= 0) ::close(fd_);
}
TcpConn TcpListener::accept(int timeout_ms) {
  const int rc = wait_ready(fd_, POLLIN, timeout_ms);
  if (rc <= 0) return TcpConn{};
  for (;;) {
    const int c = ::accept(fd_, nullptr, nullptr);
    if (c < 0 && errno == EINTR) continue;
    if (c < 0) return TcpConn{};
    int one = 1;
    ::setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return TcpConn{c};
  }
}

}  // namespace brindco::net
