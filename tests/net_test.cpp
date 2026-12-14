// Loopback smoke test for the socket layer: a framed TCP exchange and a UDP datagram, to
// de-risk real sockets in this environment before Driver 2 depends on them.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <thread>
#include <vector>

#include <net/net.hpp>
#include <shared/protocol/wire.hpp>
#include <shared/testing/check.hpp>

using namespace brindco;

int main() {
  const std::uint16_t tcp_port = 59876;
  const std::uint16_t udp_port = 59877;

  // --- TCP loopback: server counts framed messages it receives ---
  std::atomic<bool> server_ready{false};
  std::atomic<bool> accepted{false};
  std::atomic<int> frames{0};
  std::thread srv([&] {
    net::TcpListener lis(tcp_port);
    server_ready = true;
    net::TcpConn c = lis.accept(2000);
    if (!c.valid()) return;
    accepted = true;
    wire::FrameParser fp;
    std::byte buf[1024];
    while (frames.load() < 2) {
      const ssize_t n = c.recv_some(buf, sizeof(buf), 1000);
      if (n <= 0) break;
      fp.feed(buf, static_cast<std::size_t>(n));
      while (fp.next().has_value()) frames.fetch_add(1);
    }
  });

  while (!server_ready.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  net::TcpConn cli = net::TcpConn::connect("127.0.0.1", tcp_port);
  CHECK(cli.valid());

  std::vector<std::byte> out;
  proto::OrderMessage o{};
  o.clordid = ClOrdId{5};
  wire::append_frame(out, wire::Type::Order, o);
  wire::append_frame(out, wire::Type::Order, o);
  CHECK(cli.send_all(out.data(), out.size()));

  srv.join();
  CHECK(accepted.load());
  CHECK(frames.load() == 2);

  // --- UDP loopback ---
  net::UdpReceiver rx(udp_port);
  net::UdpSender tx("127.0.0.1", udp_port);
  std::vector<std::byte> dg;
  proto::MdMessage m{};
  m.seq = SeqNum{11};
  wire::append_frame(dg, wire::Type::MarketData, m);
  CHECK(tx.send(dg.data(), dg.size()));

  std::byte rbuf[1024];
  const ssize_t rn = rx.recv(rbuf, sizeof(rbuf), 1000);
  CHECK(rn > 0);
  wire::FrameParser ufp;
  ufp.feed(rbuf, static_cast<std::size_t>(rn));
  const auto uf = ufp.next();
  CHECK(uf.has_value());
  CHECK(uf->type == wire::Type::MarketData);
  const auto m2 = wire::read_payload<proto::MdMessage>(uf->payload.data(), uf->payload.size());
  CHECK(m2.seq == SeqNum{11});

  RETURN_TEST_RESULT();
}
