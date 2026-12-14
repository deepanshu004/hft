#pragma once
#include <vector>

#include <net/net.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/protocol/wire.hpp>
#include <trading_system/ports/exchange_link.hpp>

namespace brindco::app {

// Driver 2 adapter: implements the engine's ExchangeLink over TCP 1. The engine (single
// writer) calls send() to frame and transmit an order; execution reports arrive on the same
// connection via a separate ingress thread and are handed back through the engine's queue.
class TcpExchangeLink : public ExchangeLink {
 public:
  explicit TcpExchangeLink(net::TcpConn& conn) : conn_(conn) {}

  void send(const proto::OrderMessage& order) override {
    std::vector<std::byte> out;
    wire::append_frame(out, wire::Type::Order, order);
    conn_.send_all(out.data(), out.size());
  }

 private:
  net::TcpConn& conn_;
};

}  // namespace brindco::app
