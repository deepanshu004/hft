// Output-path latency: L1 synchronous barrier vs L2 async pipeline vs L3 mmap + send-immediately,
// on an identical order workload. The engine's compute (decode -> book -> strategy -> risk) is
// byte-for-byte the same across all three and is measured by latency_bench; the ONLY thing these
// levels change is the output path (durability + network send), so that is what this isolates.
//
//   L1: per group, append OrderCreated+OrderSent for both legs, then BLOCK on wait_durable (one
//       group-commit fsync), then send. The engine thread is occupied tick -> wire.
//   L2: publish every event + order to a ring and return. A journal thread fsyncs and raises a
//       durability watermark; a sender thread transmits each order ONCE IT IS DURABLE (gate).
//   L3: memcpy every event into an mmap journal (page-cache durable, ~100 ns) and hand the order
//       to a sender that transmits it IMMEDIATELY (no gate). A background thread msyncs in batches.
//       Weaker durability (page-cache-before-send, not fsync-before-send) — the honest trade.
//
// Fair measurement is everything here: each order is stamped with a single ARRIVAL time, the same
// for every path, and tick_to_wire = (order on the wire) - (its arrival). The boundary is
// identical to L1's old tick_to_trade — no level moves it. Two arrival models are run:
//   flood : every order arrives at t0 (a market event hits all at once) — stress/throughput.
//   paced : groups arrive at a fixed cadence (busy-but-sustainable) — steady-state latency.
// Timing uses clock_gettime via mono_ns(); rdtsc is x86-only and this host is arm64, so a TSC
// path would be dead code — the monotonic clock is the portable, honest choice.
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>

#include <journal/async_journal.hpp>
#include <journal/file_journal.hpp>
#include <journal/journal.hpp>
#include <journal/mmap_journal.hpp>
#include <pipeline/spin_wait.hpp>
#include <telemetry/histogram.hpp>
#include <telemetry/stage_timers.hpp>  // mono_ns()
#include <trading_system/async_output_pipeline.hpp>
#include <trading_system/engine_event.hpp>
#include <trading_system/mmap_output_pipeline.hpp>

using namespace brindco;

namespace {

constexpr std::uint64_t kGroups = 10000;  // arbitrage groups; 2 legs each => 20k orders
constexpr std::uint64_t kOrders = 2 * kGroups;

struct Scenario {
  const char* name;
  std::uint64_t pace_ns;  // inter-arrival between bursts (0 => flood)
  std::uint64_t burst;    // groups that share one arrival instant
};

struct SinkLink : ExchangeLink {
  std::uint64_t checksum = 0;
  void send(const proto::OrderMessage& m) override { checksum += m.clordid.value; }
};

struct Result {
  Histogram tick_to_wire, journal, decision;
  std::uint64_t wall_ns = 0;
  std::uint64_t checksum = 0;
  std::uint64_t fsyncs = 0;
};

EngineEvent make_event(EventType t, std::uint64_t clordid, std::uint32_t inst, std::uint8_t side) {
  EngineEvent ev{};
  ev.type = t;
  ev.clordid = clordid;
  ev.instrument = inst;
  ev.side = side;
  ev.price = 100000;
  ev.qty = 10;
  ev.ts = static_cast<std::int64_t>(clordid);
  return ev;
}

proto::OrderMessage make_order(std::uint64_t clordid, std::uint32_t inst, Side side) {
  proto::OrderMessage m{};
  m.clordid = ClOrdId{clordid};
  m.type = proto::OrdMsgType::New;
  m.instrument = InstrumentId{inst};
  m.side = side;
  m.price = Price{100000};
  m.qty = Qty{10};
  return m;
}

JournalRecord make_record(std::uint64_t seq, const EngineEvent& ev) {
  JournalRecord rec{};
  rec.seq = seq;
  rec.timestamp_ns = ev.ts;
  rec.type = static_cast<std::uint16_t>(ev.type);
  rec.payload.resize(sizeof(EngineEvent));
  std::memcpy(rec.payload.data(), &ev, sizeof(EngineEvent));
  return rec;
}

std::uint64_t arrival_of(std::uint64_t start, std::uint64_t g, const Scenario& scn) {
  return start + (g / scn.burst) * scn.pace_ns;
}

// L1: synchronous group-commit barrier, exactly as TradingEngine::on_signal does.
Result run_l1(const char* path, const Scenario& scn) {
  std::remove(path);
  Result r;
  r.tick_to_wire = Histogram(kOrders);
  r.journal = Histogram(kGroups);
  r.decision = Histogram(kGroups);
  SinkLink link;
  {
    AsyncJournal jrnl(path);
    std::uint64_t seq = 0;
    const std::uint64_t start = mono_ns();
    for (std::uint64_t g = 0; g < kGroups; ++g) {
      const std::uint64_t tick = arrival_of(start, g, scn);
      while (mono_ns() < tick) pipeline::cpu_relax();  // simulate arrival time
      const std::uint64_t proc = mono_ns();            // engine begins work on this group

      const std::array<proto::OrderMessage, 2> legs = {make_order(10 * g + 1, 1, Side::Buy),
                                                       make_order(10 * g + 2, 2, Side::Sell)};
      std::uint64_t barrier = 0;
      for (std::size_t i = 0; i < 2; ++i) {
        const std::uint8_t sc = legs[i].side == Side::Buy ? 0u : 1u;
        jrnl.append(make_record(seq++, make_event(EventType::OrderCreated, legs[i].clordid.value,
                                                   legs[i].instrument.value, sc)));
        const std::uint64_t s = jrnl.append(make_record(
            seq++, make_event(EventType::OrderSent, legs[i].clordid.value, legs[i].instrument.value,
                              sc)));
        if (s > barrier) barrier = s;
      }

      const std::uint64_t j0 = mono_ns();
      jrnl.wait_durable(barrier);  // write-ahead: BLOCKS the engine thread
      r.journal.record(mono_ns() - j0);

      for (std::size_t i = 0; i < 2; ++i) {
        link.send(legs[i]);
        r.tick_to_wire.record(mono_ns() - tick);
      }
      r.decision.record(mono_ns() - proc);  // engine-thread time this group occupied (incl. block)
    }
    r.wall_ns = mono_ns() - start;
  }
  r.checksum = link.checksum;
  std::remove(path);
  return r;
}

// L2: publish to the async pipeline and return; durability + send run on their own threads.
Result run_l2(const char* path, const Scenario& scn) {
  std::remove(path);
  Result r;
  r.decision = Histogram(kGroups);
  SinkLink link;
  {
    auto pipe = std::make_unique<AsyncOutputPipeline>(path, link);
    pipe->enable_metrics(true, kOrders);
    std::uint64_t seq = 0;
    const std::uint64_t start = mono_ns();
    for (std::uint64_t g = 0; g < kGroups; ++g) {
      const std::uint64_t tick = arrival_of(start, g, scn);
      while (mono_ns() < tick) pipeline::cpu_relax();  // simulate arrival time
      const std::uint64_t proc = mono_ns();            // engine begins work on this group

      const std::array<proto::OrderMessage, 2> legs = {make_order(10 * g + 1, 1, Side::Buy),
                                                       make_order(10 * g + 2, 2, Side::Sell)};
      for (std::size_t i = 0; i < 2; ++i) {
        const std::uint8_t sc = legs[i].side == Side::Buy ? 0u : 1u;
        OutboundCommand created{};
        created.journal_seq = seq++;
        created.event = make_event(EventType::OrderCreated, legs[i].clordid.value,
                                   legs[i].instrument.value, sc);
        pipe->publish(created);

        OutboundCommand sent{};
        sent.journal_seq = seq++;
        sent.event = make_event(EventType::OrderSent, legs[i].clordid.value,
                                legs[i].instrument.value, sc);
        sent.has_order = true;
        sent.order = legs[i];
        sent.tick_arrival_ns = tick;  // stamped with the SAME arrival time L1 uses
        pipe->publish(sent);
      }
      r.decision.record(mono_ns() - proc);  // engine-thread cost: four publishes, no blocking
    }
    pipe->drain();
    r.wall_ns = mono_ns() - start;
    r.tick_to_wire = pipe->metrics().tick_to_wire;
    r.journal = pipe->metrics().journal_latency;
    r.fsyncs = pipe->metrics().fsync_batches;
    r.checksum = link.checksum;
  }
  std::remove(path);
  return r;
}

// L3: memcpy each event into the mmap journal (write-ahead), then transmit. async (inline_send
// false) hands the order to a sender thread; inline (true) sends on this thread, no ring/handoff.
// No durability gate either way; device sync is a separate batched thread.
Result run_l3(const char* path, const Scenario& scn, bool inline_send) {
  std::remove(path);
  Result r;
  r.decision = Histogram(kGroups);
  SinkLink link;
  {
    MmapJournal::Config jcfg;
    jcfg.file_size = std::size_t{1} << 26;  // 64 MiB: ample for 20k * ~66 B, quick to preallocate
    jcfg.sync_interval_us = 2000;           // msync every ~2 ms...
    jcfg.sync_bytes = 1u << 16;             // ...or every 64 KiB of events, whichever first
    auto pipe = std::make_unique<MmapOutputPipeline>(path, link, jcfg, inline_send);
    pipe->enable_metrics(true, kOrders);
    std::uint64_t seq = 0;
    const std::uint64_t start = mono_ns();
    for (std::uint64_t g = 0; g < kGroups; ++g) {
      const std::uint64_t tick = arrival_of(start, g, scn);
      while (mono_ns() < tick) pipeline::cpu_relax();  // simulate arrival time
      const std::uint64_t proc = mono_ns();            // engine begins work on this group

      const std::array<proto::OrderMessage, 2> legs = {make_order(10 * g + 1, 1, Side::Buy),
                                                       make_order(10 * g + 2, 2, Side::Sell)};
      for (std::size_t i = 0; i < 2; ++i) {
        const std::uint8_t sc = legs[i].side == Side::Buy ? 0u : 1u;
        pipe->publish_journal_only(
            seq++, make_event(EventType::OrderCreated, legs[i].clordid.value,
                              legs[i].instrument.value, sc));
        pipe->publish_order(seq++,
                            make_event(EventType::OrderSent, legs[i].clordid.value,
                                       legs[i].instrument.value, sc),
                            legs[i], tick);  // same arrival time L1/L2 use
      }
      r.decision.record(mono_ns() - proc);  // engine-thread cost: 2 memcpys + 2 ring pushes
    }
    pipe->drain();
    r.wall_ns = mono_ns() - start;
    r.tick_to_wire = pipe->metrics().tick_to_wire;
    r.journal = pipe->metrics().journal_append;  // the ~100 ns engine-thread mmap append
    r.fsyncs = pipe->journal().metrics().msync_calls;
    r.checksum = link.checksum;
  }
  std::remove(path);
  return r;
}

// "Journal append, before vs after": the raw per-append cost of each mechanism, isolated from any
// send. Reported as a batched mean (N appends / N, which removes the per-call timer overhead that
// would otherwise swamp a ~100 ns operation) plus a per-call p50/p99 for the tail.
void append_microbench() {
  constexpr std::uint64_t kN = 100000;
  const EngineEvent ev = make_event(EventType::OrderSent, 1, 1, 0);

  std::printf("=== journal append microbench (%llu appends, payload %zu B) ===\n",
              static_cast<unsigned long long>(kN), sizeof(EngineEvent));
  std::printf("  %-26s %10s  %10s  %12s\n", "mechanism", "mean ns", "p50 ns", "p99 ns");

  // L3 mmap append: memcpy + atomic bump, no syscall.
  {
    const char* p = "mb_mmap.journal";
    std::remove(p);
    MmapJournal::Config c;
    c.file_size = std::size_t{1} << 26;
    MmapJournal j(p, c);
    for (int i = 0; i < 2000; ++i)  // warm up: fault the pages we will write
      j.append(static_cast<std::uint64_t>(i), ev.ts, 3, &ev, sizeof(ev));
    Histogram h(kN);
    const std::uint64_t t0 = mono_ns();
    for (std::uint64_t i = 0; i < kN; ++i) {
      const std::uint64_t a = mono_ns();
      j.append(i, ev.ts, 3, &ev, sizeof(ev));
      h.record(mono_ns() - a);
    }
    const double mean = static_cast<double>(mono_ns() - t0) / static_cast<double>(kN);
    std::printf("  %-26s %10.1f  %10llu  %12llu\n", "L3 mmap (memcpy)", mean,
                static_cast<unsigned long long>(h.p50()), static_cast<unsigned long long>(h.p99()));
    std::remove(p);
  }

  // L1 AsyncJournal append: enqueue under a mutex, bg thread does the I/O (no wait here).
  {
    const char* p = "mb_async.journal";
    std::remove(p);
    AsyncJournal j(p);
    JournalRecord rec = make_record(1, ev);
    Histogram h(kN);
    const std::uint64_t t0 = mono_ns();
    for (std::uint64_t i = 0; i < kN; ++i) {
      rec.seq = i;
      const std::uint64_t a = mono_ns();
      j.append(rec);
      h.record(mono_ns() - a);
    }
    const double mean = static_cast<double>(mono_ns() - t0) / static_cast<double>(kN);
    std::printf("  %-26s %10.1f  %10llu  %12llu\n", "L1 async (enqueue)", mean,
                static_cast<unsigned long long>(h.p50()), static_cast<unsigned long long>(h.p99()));
    std::remove(p);
  }

  // Baseline FileJournal: write() syscall per append, THEN F_FULLFSYNC to the platter per record.
  // This is the "before" — the ~37 us the brief is replacing (here per single record, synchronous).
  {
    const char* p = "mb_file.journal";
    std::remove(p);
    FileJournal j(p);
    JournalRecord rec = make_record(1, ev);
    Histogram h(kN / 10);  // fewer: each is a real fsync, so this is slow by design
    const std::uint64_t t0 = mono_ns();
    for (std::uint64_t i = 0; i < kN / 10; ++i) {
      rec.seq = i;
      const std::uint64_t a = mono_ns();
      j.append(rec);
      j.wait_durable(rec.seq);  // F_FULLFSYNC: durable-to-platter, the correctness-first baseline
      h.record(mono_ns() - a);
    }
    const double mean = static_cast<double>(mono_ns() - t0) / static_cast<double>(kN / 10);
    std::printf("  %-26s %10.1f  %10llu  %12llu\n", "baseline file (write+fsync)", mean,
                static_cast<unsigned long long>(h.p50()), static_cast<unsigned long long>(h.p99()));
    std::remove(p);
  }
  std::printf("\n");
}

void row(const char* name, Histogram& h) {
  std::printf("    %-17s p50=%9llu  p99=%10llu  p99.9=%10llu  max=%11llu\n", name,
              static_cast<unsigned long long>(h.p50()), static_cast<unsigned long long>(h.p99()),
              static_cast<unsigned long long>(h.p999()), static_cast<unsigned long long>(h.max()));
}

double per_sec(std::uint64_t n, std::uint64_t ns) {
  return ns == 0 ? 0.0 : static_cast<double>(n) * 1e9 / static_cast<double>(ns);
}

void report(const Scenario& scn, Result& l1, Result& l2, Result& l3, Result& l3i) {
  std::printf("=== scenario: %s ===\n", scn.name);
  std::printf("  L1 (synchronous barrier)            all times in ns\n");
  row("tick_to_wire", l1.tick_to_wire);
  row("journal_wait", l1.journal);
  row("engine_busy/grp", l1.decision);
  std::printf("    throughput        %10.0f orders/sec  (wall %.3f s)\n", per_sec(kOrders, l1.wall_ns),
              static_cast<double>(l1.wall_ns) / 1e9);
  std::printf("  L2 (async pipeline, durable-before-send)\n");
  row("tick_to_wire", l2.tick_to_wire);
  row("journal_latency", l2.journal);
  row("tick_to_decision", l2.decision);
  std::printf("    throughput        %10.0f orders/sec  (wall %.3f s)\n", per_sec(kOrders, l2.wall_ns),
              static_cast<double>(l2.wall_ns) / 1e9);
  std::printf("    fsyncs            %llu  (%.0f orders/fsync via group commit)\n",
              static_cast<unsigned long long>(l2.fsyncs),
              l2.fsyncs ? static_cast<double>(kOrders) / static_cast<double>(l2.fsyncs) : 0.0);
  std::printf("  L3 (mmap + send-immediately, page-cache-before-send)\n");
  row("tick_to_wire", l3.tick_to_wire);
  row("journal_append", l3.journal);
  row("tick_to_decision", l3.decision);
  std::printf("    throughput        %10.0f orders/sec  (wall %.3f s)\n", per_sec(kOrders, l3.wall_ns),
              static_cast<double>(l3.wall_ns) / 1e9);
  std::printf("    msyncs            %llu  (%.0f orders/msync, async off the order path)\n",
              static_cast<unsigned long long>(l3.fsyncs),
              l3.fsyncs ? static_cast<double>(kOrders) / static_cast<double>(l3.fsyncs) : 0.0);
  std::printf("  L3-inline (mmap + send on the engine thread, no sender/queue)\n");
  row("tick_to_wire", l3i.tick_to_wire);
  row("journal_append", l3i.journal);
  row("tick_to_decision", l3i.decision);
  std::printf("    throughput        %10.0f orders/sec  (wall %.3f s)\n", per_sec(kOrders, l3i.wall_ns),
              static_cast<double>(l3i.wall_ns) / 1e9);
  std::printf("  -> engine-thread busy/group p50: L1 %llu (fsync)  L2 %llu  L3 %llu  L3i %llu ns\n",
              static_cast<unsigned long long>(l1.decision.p50()),
              static_cast<unsigned long long>(l2.decision.p50()),
              static_cast<unsigned long long>(l3.decision.p50()),
              static_cast<unsigned long long>(l3i.decision.p50()));
  std::printf("  -> tick_to_wire p50:   L1 %llu  L2 %llu  L3 %llu  L3i %llu ns\n",
              static_cast<unsigned long long>(l1.tick_to_wire.p50()),
              static_cast<unsigned long long>(l2.tick_to_wire.p50()),
              static_cast<unsigned long long>(l3.tick_to_wire.p50()),
              static_cast<unsigned long long>(l3i.tick_to_wire.p50()));
  std::printf("  -> tick_to_wire p99.9: L1 %llu  L2 %llu  L3 %llu  L3i %llu ns\n\n",
              static_cast<unsigned long long>(l1.tick_to_wire.p999()),
              static_cast<unsigned long long>(l2.tick_to_wire.p999()),
              static_cast<unsigned long long>(l3.tick_to_wire.p999()),
              static_cast<unsigned long long>(l3i.tick_to_wire.p999()));
}

}  // namespace

bool matched(std::initializer_list<std::uint64_t> sums) {
  std::uint64_t first = *sums.begin();
  for (std::uint64_t s : sums) if (s != first) return false;
  return true;
}

int main() {
  std::printf("Output-path latency: L1 barrier vs L2 async (durable-before-send) vs L3 mmap async "
              "vs L3 inline (send on engine thread) — %llu orders per scenario\n\n",
              static_cast<unsigned long long>(kOrders));

  append_microbench();

  const Scenario flood{"flood (all orders arrive at t0)", 0, kGroups};
  const Scenario paced100{"paced sustainable (one group / 100 us)", 100000, 1};
  const Scenario paced50{"paced aggressive (one group / 50 us)", 50000, 1};

  Result f1 = run_l1("pb_f1.journal", flood);
  Result f2 = run_l2("pb_f2.journal", flood);
  Result f3 = run_l3("pb_f3.journal", flood, false);
  Result f3i = run_l3("pb_f3i.journal", flood, true);
  report(flood, f1, f2, f3, f3i);

  Result a1 = run_l1("pb_a1.journal", paced100);
  Result a2 = run_l2("pb_a2.journal", paced100);
  Result a3 = run_l3("pb_a3.journal", paced100, false);
  Result a3i = run_l3("pb_a3i.journal", paced100, true);
  report(paced100, a1, a2, a3, a3i);

  Result b1 = run_l1("pb_b1.journal", paced50);
  Result b2 = run_l2("pb_b2.journal", paced50);
  Result b3 = run_l3("pb_b3.journal", paced50, false);
  Result b3i = run_l3("pb_b3i.journal", paced50, true);
  report(paced50, b1, b2, b3, b3i);

  if (!matched({f1.checksum, f2.checksum, f3.checksum, f3i.checksum}) ||
      !matched({a1.checksum, a2.checksum, a3.checksum, a3i.checksum}) ||
      !matched({b1.checksum, b2.checksum, b3.checksum, b3i.checksum})) {
    std::fprintf(stderr, "MISMATCH: the paths did not send the identical orders\n");
    return 1;
  }
  std::printf("all paths sent the identical %llu orders in each scenario (checksums match)\n",
              static_cast<unsigned long long>(kOrders));
  return 0;
}
