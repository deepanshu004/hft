// Driver 2 - the Exchange process. Publishes market data over UDP, applies it to its own
// matching book, accepts orders over TCP 1 (returning execution reports), and serves
// retransmission requests over TCP 2. A deliberate contiguous UDP gap is injected once, so the
// EMSX has something to detect and recover.
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <thread>
#include <vector>

#include <exchange_simulator/matching_engine.hpp>
#include <exchange_simulator/stream_generator.hpp>
#include <net/net.hpp>
#include <shared/protocol/wire.hpp>

using namespace brindco;

namespace {
constexpr std::uint16_t kMdPort = 59801;     // UDP market data -> EMSX
constexpr std::uint16_t kOrderPort = 59802;  // TCP 1 orders / reports
constexpr std::uint16_t kQueryPort = 59803;  // TCP 2 query / retransmit
}  // namespace

int main(int argc, char** argv) {
  std::signal(SIGPIPE, SIG_IGN);  // writing to a closed peer returns EPIPE, not a fatal signal
  const std::size_t n = (argc > 1) ? static_cast<std::size_t>(std::atoll(argv[1])) : 20000;

  sim::StreamSpec spec;
  spec.total_messages = n;
  spec.burst_messages = n / 2;
  sim::StreamGenerator gen(spec);
  std::vector<proto::MdMessage> stream;
  stream.reserve(n);
  gen.generate([&](const proto::MdMessage& m) { stream.push_back(m); });

  sim::MatchingEngine exch;

  // Inject one deliberate UDP gap in the middle of the stream.
  const std::uint64_t gap_from = n / 2;
  const std::uint64_t gap_to = gap_from + 49;

  net::TcpListener order_listener(kOrderPort);
  net::TcpListener query_listener(kQueryPort);
  std::fprintf(stderr, "[exchange] waiting for EMSX on TCP1(%u) + TCP2(%u)...\n", kOrderPort,
               kQueryPort);
  net::TcpConn order_conn = order_listener.accept(15000);
  net::TcpConn query_conn = query_listener.accept(15000);
  if (!order_conn.valid() || !query_conn.valid()) {
    std::fprintf(stderr, "[exchange] EMSX did not connect; aborting\n");
    return 1;
  }
  net::UdpSender md_pub("127.0.0.1", kMdPort);
  std::fprintf(stderr, "[exchange] EMSX connected; publishing %zu messages (gap %llu..%llu)\n", n,
               static_cast<unsigned long long>(gap_from), static_cast<unsigned long long>(gap_to));

  wire::FrameParser order_parser;
  wire::FrameParser query_parser;
  std::size_t orders = 0, fills = 0, retransmits = 0, dropped = 0;
  std::byte rbuf[65536];

  auto drain_orders = [&]() -> bool {  // returns true when the peer has closed
    for (;;) {
      const ssize_t r = order_conn.recv_some(rbuf, sizeof(rbuf), 0);
      if (r == 0) return false;
      if (r < 0) return true;
      order_parser.feed(rbuf, static_cast<std::size_t>(r));
      while (auto f = order_parser.next()) {
        if (f->type != wire::Type::Order) continue;
        const auto om = wire::read_payload<proto::OrderMessage>(f->payload.data(), f->payload.size());
        const auto reports = exch.submit(om);
        ++orders;
        std::vector<std::byte> out;
        for (const auto& rep : reports) {
          wire::append_frame(out, wire::Type::Report, rep);
          if (rep.type == proto::ReportType::Fill || rep.type == proto::ReportType::PartialFill) {
            ++fills;
          }
        }
        order_conn.send_all(out.data(), out.size());
      }
    }
  };

  auto drain_queries = [&]() -> bool {
    for (;;) {
      const ssize_t r = query_conn.recv_some(rbuf, sizeof(rbuf), 0);
      if (r == 0) return false;
      if (r < 0) return true;
      query_parser.feed(rbuf, static_cast<std::size_t>(r));
      while (auto f = query_parser.next()) {
        if (f->type != wire::Type::Query) continue;
        const auto q = wire::read_payload<proto::QueryMessage>(f->payload.data(), f->payload.size());
        if (q.type != proto::QueryType::Retransmit) continue;
        std::vector<std::byte> out;
        for (std::uint64_t s = q.from_seq.value; s <= q.to_seq.value && s <= stream.size(); ++s) {
          wire::append_frame(out, wire::Type::MarketData, stream[s - 1]);
        }
        query_conn.send_all(out.data(), out.size());
        ++retransmits;
      }
    }
  };

  for (std::size_t i = 0; i < stream.size(); ++i) {
    const proto::MdMessage& m = stream[i];
    exch.apply_md(m);
    const bool drop = (m.seq.value >= gap_from && m.seq.value <= gap_to);
    if (!drop) {
      std::vector<std::byte> dg;
      wire::append_frame(dg, wire::Type::MarketData, m);
      md_pub.send(dg.data(), dg.size());
    } else {
      ++dropped;
    }
    if ((i & 255) == 0) {
      drain_orders();
      drain_queries();
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
  }

  // End-of-stream over UDP, then keep serving TCP 1 (orders) and TCP 2 (retransmit) until the
  // EMSX finishes and closes its order session (the EMSX can lag, being fsync-bound) or a cap.
  {
    std::vector<std::byte> dg;
    wire::append_control(dg, wire::Type::EndOfStream);
    md_pub.send(dg.data(), dg.size());
  }
  bool order_closed = false;
  const auto cap = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (!order_closed && std::chrono::steady_clock::now() < cap) {
    order_closed = drain_orders();
    drain_queries();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  std::fprintf(stderr,
               "[exchange] done: orders=%zu fills=%zu retransmit-requests=%zu udp-dropped=%zu\n",
               orders, fills, retransmits, dropped);
  return 0;
}
