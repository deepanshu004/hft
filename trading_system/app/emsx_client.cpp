// Driver 2 - the EMSX process. Subscribes to market data over UDP, trades the same engine
// core over TCP 1, and recovers detected UDP gaps by retransmission over TCP 2. Hybrid single
// writer: UDP and TCP-report ingress run on their own threads and only enqueue; one writer
// thread owns all engine state.
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include <journal/async_journal.hpp>
#include <net/net.hpp>
#include <shared/protocol/wire.hpp>
#include <shared/time/clock.hpp>
#include <trading_system/trading_engine.hpp>

#include "tcp_exchange_link.hpp"

using namespace brindco;

namespace
{
  constexpr std::uint16_t kMdPort = 59801;
  constexpr std::uint16_t kOrderPort = 59802;
  constexpr std::uint16_t kQueryPort = 59803;

  struct Event
  {
    enum Kind
    {
      MarketData,
      Report,
      EndOfStream
    } kind;
    proto::MdMessage md{};
    proto::ReportMessage rep{};
  };

  class EventQueue
  {
  public:
    void push(Event e)
    {
      {
        std::lock_guard<std::mutex> lk(m_);
        q_.push_back(e);
      }
      cv_.notify_one();
    }
    bool pop(Event &out, int timeout_ms)
    {
      std::unique_lock<std::mutex> lk(m_);
      if (!cv_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]
                        { return !q_.empty(); }))
      {
        return false;
      }
      out = q_.front();
      q_.pop_front();
      return true;
    }

  private:
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<Event> q_;
  };
} // namespace

int main()
{
  std::signal(SIGPIPE, SIG_IGN); // writing to a closed peer returns EPIPE, not a fatal signal
  RealClock clock;

  // Initiate the UDP Receiver
  net::UdpReceiver md_rx(kMdPort); // bind BEFORE connecting, so no early datagrams are lost

  // Request to Make TCP Connection
  net::TcpConn order_conn = net::TcpConn::connect("127.0.0.1", kOrderPort);
  net::TcpConn query_conn = net::TcpConn::connect("127.0.0.1", kQueryPort);

  if (!order_conn.valid() || !query_conn.valid())
  {
    std::fprintf(stderr, "[emsx] could not connect to the exchange\n");
    return 1;
  }

  std::fprintf(stderr, "[emsx] connected; subscribing to market data\n");

  // Initialize the trading engine dependencies
  EngineConfig cfg;
  cfg.risk_limits.max_orders_per_sec = 1000000; // don't throttle the demo
  const char *kJournalPath = "emsx_client.journal";
  std::remove(kJournalPath);          // start each run from a clean log (it is opened O_APPEND)
  AsyncJournal journal(kJournalPath); // L1 group-commit: keeps up with the burst

  // This object wraps our already-established TCP order connection.
  // The trading engine does not need to know how to create TCP sockets or serialize network messages. The adapter handles that responsibility.
  app::TcpExchangeLink link(order_conn);

  // Construct the trading engine
  TradingEngine engine(cfg, link, journal, clock);

  // Initialize threads for — Single-writer architecture
  // After creating the trading engine, the application initializes its event queue and starts the ingress threads.
  EventQueue queue;
  std::atomic<bool> running{true};

  // UDP ingress: one frame per datagram, Fetch the message and decode it and place it in the Queue
  std::thread udp_thread([&]
                         {
    std::byte buf[65536];
    while (running.load()) {
      const ssize_t n = md_rx.recv(buf, sizeof(buf), 200);
      if (n <= 0) continue;
      if (static_cast<std::size_t>(n) < wire::kFrameHeader) continue;
      std::uint16_t t = 0;
      std::uint32_t len = 0;
      std::memcpy(&t, buf, 2);
      std::memcpy(&len, buf + 2, 4);
      const auto type = static_cast<wire::Type>(t);
      if (type == wire::Type::MarketData) {
        Event e{Event::MarketData};
        e.md = wire::read_payload<proto::MdMessage>(buf + wire::kFrameHeader, len);
        queue.push(e);
      } else if (type == wire::Type::EndOfStream) {
        queue.push(Event{Event::EndOfStream});
      }
    } });

  // TCP 1 ingress: execution reports (a byte stream, so framed).
  // Execution Report Thread using TCP 1. Connection
  std::thread report_thread([&]
                            {
    wire::FrameParser fp;
    std::byte buf[65536];
    while (running.load()) {
      const ssize_t n = order_conn.recv_some(buf, sizeof(buf), 200);
      if (n == 0) continue;
      if (n < 0) break;
      fp.feed(buf, static_cast<std::size_t>(n));
      while (auto f = fp.next()) {
        if (f->type == wire::Type::Report) {
          Event e{Event::Report};
          e.rep = wire::read_payload<proto::ReportMessage>(f->payload.data(), f->payload.size());
          queue.push(e);
        } else if (f->type == wire::Type::EndOfStream) {
          queue.push(Event{Event::EndOfStream});
        }
      }
    } });

  // Synchronous gap recovery over TCP 2 (writer thread only).
  auto recover_gap = [&](ChannelId ch, std::uint64_t from, std::uint64_t to) -> std::uint64_t
  {
    proto::QueryMessage q{};
    q.type = proto::QueryType::Retransmit;
    q.channel = ch;
    q.from_seq = SeqNum{from};
    q.to_seq = SeqNum{to};
    std::vector<std::byte> out;
    wire::append_frame(out, wire::Type::Query, q);
    if (!query_conn.send_all(out.data(), out.size()))
      return 0;

    const std::uint64_t need = to - from + 1;
    std::uint64_t applied = 0;
    wire::FrameParser fp;
    std::byte buf[65536];

    while (applied < need)
    {
      const ssize_t n = query_conn.recv_some(buf, sizeof(buf), 3000);
      if (n <= 0)
        break;
      fp.feed(buf, static_cast<std::size_t>(n));
      while (auto f = fp.next())
      {
        if (f->type != wire::Type::MarketData)
          continue;
        const auto mm =
            wire::read_payload<proto::MdMessage>(f->payload.data(), f->payload.size());
        engine.on_market_data(mm);
        ++applied;
      }
    }
    return applied;
  };

  // Writer loop (single writer of all engine state).
  std::uint64_t expected = 1;
  std::uint64_t recovered = 0;
  std::size_t gaps = 0;
  std::size_t md_applied = 0;
  auto last_event = std::chrono::steady_clock::now();

  // Infinite Loop
  for (;;)
  {
    Event e;
    // fetch the msg from the queue, stored in e and max waiting timeout .5 sec
    if (!queue.pop(e, 500))
    {
      // If no event present in the Queue, then last event time and if they are more than 3 second then stop the server
      if (std::chrono::steady_clock::now() - last_event > std::chrono::seconds(3))
        break;
      continue;
    }

    // update last event time
    last_event = std::chrono::steady_clock::now();

    // if stream sends the event as END_OF_STREAM, then we stop our system
    if (e.kind == Event::EndOfStream)
      break;
    if (e.kind == Event::Report)
    {

      // Report Data coming from the Exchange - Update OMS, Order Execution Engine और Portfolio
      engine.deliver_report(e.rep);

      // Process pending internal work or events
      engine.pump();

      continue;
    }

    // MarketData
    const std::uint64_t seq = e.md.seq.value; // integer sequence number - Detect message missed or Duplicate
    if (seq < expected)
      continue; // Duplicate message read
    if (seq > expected)
    { // Message Seq Gap Detected and now recover it
      ++gaps;
      // Register the gaps - 105 - 108
      recovered += recover_gap(e.md.channel, expected, seq - 1);
    }
    // Trading Engine Fun Call and Internaly it make Market Data Handler module
    engine.on_market_data(e.md);

    ++md_applied;
    expected = seq + 1;
  }

  running.store(false);
  udp_thread.join();
  report_thread.join();

  const auto stock_pos = engine.portfolio().position(cfg.stock);
  const auto future_pos = engine.portfolio().position(cfg.future);
  std::fprintf(stderr,
               "[emsx] done: md_applied=%zu gaps=%zu recovered=%llu orders_sent=%zu  "
               "position stock=%lld future=%lld\n",
               md_applied, gaps, static_cast<unsigned long long>(recovered),
               engine.gateway().sent_count(), static_cast<long long>(stock_pos.value),
               static_cast<long long>(future_pos.value));

  // Keep the journal on disk so the event log can be inspected after the run (it was being
  // deleted here before, which is why no events ever showed up in the file). It is cleared at
  // the start of the next run. Delete it yourself with: rm emsx_client.journal
  std::fprintf(stderr, "[emsx] engine events journaled to %s (kept for inspection)\n",
               kJournalPath);
  return 0;
}
