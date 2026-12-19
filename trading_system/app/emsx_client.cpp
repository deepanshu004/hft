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
#include "tcp_recovery_link.hpp"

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

  // Gap recovery is orchestrated by the engine (via the MarketDataHandler); this adapter performs
  // the actual TCP-2 retransmission requests on the writer thread. The engine detects the gap,
  // asks for the range, and backfills its book — emsx_client no longer tracks sequence itself.
  app::TcpRecoveryLink recovery_link(query_conn);
  engine.set_recovery_link(&recovery_link);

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

  // Writer loop (single writer of all engine state). Sequence/duplicate/gap handling lives in the
  // engine's MarketDataHandler now — the loop just hands each market-data message to the engine.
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

    // MarketData. The engine's MarketDataHandler detects duplicates (dropped) and sequence gaps
    // (recovered synchronously via the TCP-2 recovery link, which backfills the book and gates the
    // strategy until the feed is whole). No sequence bookkeeping here — one owner, in the engine.
    engine.on_market_data(e.md);
    ++md_applied;
  }

  running.store(false);
  udp_thread.join();
  report_thread.join();

  const auto stock_pos = engine.portfolio().position(cfg.stock);
  const auto future_pos = engine.portfolio().position(cfg.future);
  std::fprintf(stderr,
               "[emsx] done: md_applied=%zu gaps=%llu recovered=%llu retransmit-reqs=%zu "
               "in_sync=%d orders_sent=%zu  position stock=%lld future=%lld\n",
               md_applied, static_cast<unsigned long long>(engine.gaps_detected()),
               static_cast<unsigned long long>(engine.md_recovered()), recovery_link.requests(),
               engine.feed_in_sync() ? 1 : 0, engine.gateway().sent_count(),
               static_cast<long long>(stock_pos.value), static_cast<long long>(future_pos.value));

  // Keep the journal on disk so the event log can be inspected after the run (it was being
  // deleted here before, which is why no events ever showed up in the file). It is cleared at
  // the start of the next run. Delete it yourself with: rm emsx_client.journal
  std::fprintf(stderr, "[emsx] engine events journaled to %s (kept for inspection)\n",
               kJournalPath);
  return 0;
}
