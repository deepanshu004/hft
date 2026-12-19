#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include <net/net.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/protocol/wire.hpp>
#include <shared/types/ids.hpp>
#include <trading_system/ports/recovery_link.hpp>

namespace brindco::app {

// Driver 2 recovery adapter: the engine asks for a missing market-data range and this performs the
// actual TCP-2 request — send a Query{Retransmit}, then collect the replayed MarketData frames
// until the range is satisfied (or the link stalls). It runs on the single writer thread, exactly
// where the old inline recovery ran, so the single-writer invariant is unchanged. The engine, not
// this adapter, decides WHAT to recover and backfills the book; the adapter only moves bytes.
class TcpRecoveryLink : public RecoveryLink {
 public:
  explicit TcpRecoveryLink(net::TcpConn& conn) : conn_(conn) {}

  std::vector<proto::MdMessage> request(ChannelId channel, std::uint64_t from,
                                        std::uint64_t to) override {
    std::vector<proto::MdMessage> out;
    if (to < from) return out;

    proto::QueryMessage q{};
    q.type = proto::QueryType::Retransmit;
    q.channel = channel;
    q.from_seq = SeqNum{from};
    q.to_seq = SeqNum{to};
    std::vector<std::byte> req;
    wire::append_frame(req, wire::Type::Query, q);
    if (!conn_.send_all(req.data(), req.size())) return out;

    const std::uint64_t need = to - from + 1;
    wire::FrameParser fp;
    std::byte buf[65536];
    while (out.size() < need) {
      const ssize_t n = conn_.recv_some(buf, sizeof(buf), 3000);
      if (n <= 0) break;  // timeout / peer closed -> partial (engine keeps the feed out-of-sync)
      fp.feed(buf, static_cast<std::size_t>(n));
      while (auto f = fp.next()) {
        if (f->type != wire::Type::MarketData) continue;
        out.push_back(wire::read_payload<proto::MdMessage>(f->payload.data(), f->payload.size()));
      }
    }
    ++requests_;
    return out;
  }

  std::size_t requests() const { return requests_; }

 private:
  net::TcpConn& conn_;
  std::size_t requests_ = 0;
};

}  // namespace brindco::app
