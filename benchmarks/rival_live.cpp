// 5.6 (live validation) - The price of a microsecond, resolved by the REAL exchange.
//
// Where rival_sweep models the race analytically, this injects both participants into the real
// MatchingEngine: market data and both sides' orders are replayed in timestamp (arrival) order,
// so the exchange's own FIFO matching decides who captures each opportunity's liquidity, and the
// real fair-requote (which cancels the dislocated quote) sets the window — it is NOT a parameter.
// This is the check that the analytical curve isn't just arithmetic.
//
//   rival_live [--rival-latency NS] [--your-qty N] [--rival-qty N] [--messages N]
//              [--sweep-max NS] [--points N] [--label NAME] [--results PATH]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <exchange_simulator/matching_engine.hpp>
#include <exchange_simulator/stream_generator.hpp>
#include <trading_system/order_book.hpp>
#include <trading_system/strategy_engine.hpp>

using namespace brindco;

namespace {

struct Opp {
  std::int64_t t_ns;
  SignalLeg future_leg;  // the contested leg (the dislocated future quote, finite size)
};

// Enumerate opportunities (and their future leg) by running the real StrategyEngine.
std::vector<proto::MdMessage> gen_stream(std::size_t messages, std::vector<Opp>& opps) {
  sim::StreamSpec spec;
  spec.total_messages = messages;
  spec.burst_messages = messages / 2;
  sim::StreamGenerator gen(spec);

  std::vector<proto::MdMessage> stream;
  stream.reserve(messages);
  OrderBook stock;
  OrderBook future;
  const StrategyConfig scfg;
  StrategyEngine strat(scfg);

  gen.generate([&](const proto::MdMessage& m) {
    stream.push_back(m);
    if (m.instrument == scfg.stock) {
      stock.apply(m);
    } else {
      future.apply(m);
    }
    if (const auto sig = strat.evaluate(stock, future)) {
      opps.push_back(Opp{m.exch_ts_ns, sig->legs[0]});  // legs[0] is always the future leg
    }
  });
  return stream;
}

struct Ev {
  std::int64_t ts;
  int kind;  // 0 = market data, 1 = your order, 2 = rival order
  std::size_t idx;
};

// Replay through the real exchange at the given latencies; return our captured share (%) of the
// contested future leg.
double live_capture(const std::vector<proto::MdMessage>& stream, const std::vector<Opp>& opps,
                    std::int64_t your_lat, std::int64_t rival_lat, std::int64_t your_qty,
                    std::int64_t rival_qty) {
  std::vector<Ev> evs;
  evs.reserve(stream.size() + opps.size() * 2);
  for (std::size_t i = 0; i < stream.size(); ++i) evs.push_back({stream[i].exch_ts_ns, 0, i});
  for (std::size_t j = 0; j < opps.size(); ++j) {
    evs.push_back({opps[j].t_ns + your_lat, 1, j});
    evs.push_back({opps[j].t_ns + rival_lat, 2, j});
  }
  // Timestamp order; at an equal timestamp, apply market data before orders.
  std::stable_sort(evs.begin(), evs.end(),
                   [](const Ev& a, const Ev& b) { return a.ts != b.ts ? a.ts < b.ts : a.kind < b.kind; });

  sim::MatchingEngine exch;
  std::uint64_t clid = 1;
  std::int64_t your_filled = 0;
  std::int64_t your_wanted = 0;

  for (const Ev& e : evs) {
    if (e.kind == 0) {
      exch.apply_md(stream[e.idx]);
      continue;
    }
    const SignalLeg& leg = opps[e.idx].future_leg;
    proto::OrderMessage om{};
    om.clordid = ClOrdId{clid++};
    om.type = proto::OrdMsgType::New;
    om.instrument = leg.instrument;
    om.side = leg.side;
    om.price = leg.price;
    om.qty = Qty{e.kind == 1 ? your_qty : rival_qty};
    const auto reports = exch.submit(om);
    if (e.kind == 1) {
      your_wanted += your_qty;
      for (const auto& r : reports) {
        if (r.type == proto::ReportType::Fill || r.type == proto::ReportType::PartialFill) {
          your_filled += r.fill_qty.value;
        }
      }
    }
  }
  return your_wanted > 0 ? 100.0 * static_cast<double>(your_filled) / static_cast<double>(your_wanted)
                         : 0.0;
}

std::int64_t arg_ns(int& i, int argc, char** argv, std::int64_t def) {
  return (i + 1 < argc) ? std::strtoll(argv[++i], nullptr, 10) : def;
}

}  // namespace

int main(int argc, char** argv) {
  std::int64_t rival_latency = 50'000;
  std::int64_t your_qty = 10;
  std::int64_t rival_qty = 50;
  std::int64_t sweep_max = 4'000'000;  // 4ms — wide enough to cross the real fair-requote window
  int points = 21;
  std::size_t messages = 100'000;
  std::string label = "live";
  std::string results = "benchmarks/results/rival_live.csv";

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--label" && i + 1 < argc) label = argv[++i];
    else if (a == "--results" && i + 1 < argc) results = argv[++i];
    else if (a == "--rival-latency") rival_latency = arg_ns(i, argc, argv, rival_latency);
    else if (a == "--your-qty") your_qty = arg_ns(i, argc, argv, your_qty);
    else if (a == "--rival-qty") rival_qty = arg_ns(i, argc, argv, rival_qty);
    else if (a == "--sweep-max") sweep_max = arg_ns(i, argc, argv, sweep_max);
    else if (a == "--points") points = static_cast<int>(arg_ns(i, argc, argv, points));
    else if (a == "--messages") messages = static_cast<std::size_t>(arg_ns(i, argc, argv, static_cast<std::int64_t>(messages)));
  }
  if (points < 2) points = 2;

  std::vector<Opp> opps;
  const std::vector<proto::MdMessage> stream = gen_stream(messages, opps);

  std::printf("=== 5.6 live validation (race resolved by the real MatchingEngine) ===\n");
  std::printf("opportunities=%zu  rival_latency=%lldus  your_qty=%lld  rival_qty=%lld\n",
              opps.size(), static_cast<long long>(rival_latency / 1000),
              static_cast<long long>(your_qty), static_cast<long long>(rival_qty));
  std::printf("the window below is REAL — set by when the fair-requote cancels the dislocated quote\n\n");
  std::printf("  your_latency(us)   delta_vs_rival(us)   live_capture(%%)\n");

  std::filesystem::path rp(results);
  std::error_code ec;
  if (rp.has_parent_path()) std::filesystem::create_directories(rp.parent_path(), ec);
  const bool existed = std::filesystem::exists(rp);
  std::ofstream csv(results, std::ios::app);
  if (csv && !existed) csv << "label,rival_latency_us,your_latency_us,delta_us,live_capture_pct\n";

  const double step = static_cast<double>(sweep_max) / (points - 1);
  for (int k = 0; k < points; ++k) {
    const std::int64_t your_lat = static_cast<std::int64_t>(step * k);
    const double cap = live_capture(stream, opps, your_lat, rival_latency, your_qty, rival_qty);
    std::printf("  %14lld   %+17lld   %13.1f\n", static_cast<long long>(your_lat / 1000),
                static_cast<long long>((your_lat - rival_latency) / 1000), cap);
    if (csv) csv << label << ',' << (rival_latency / 1000) << ',' << (your_lat / 1000) << ','
                 << ((your_lat - rival_latency) / 1000) << ',' << cap << '\n';
  }
  std::printf("\nCurve written to %s\n", results.c_str());
  return 0;
}
