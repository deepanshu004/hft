// 5.6 - The price of a microsecond.
//
// A rival competes for the SAME arbitrage opportunities as our engine, after a fixed reaction
// latency. We reuse the real StrategyEngine to enumerate the opportunities (so "same
// opportunities" is true by construction), then sweep OUR latency from well ahead of the rival
// to well behind and chart the share of opportunities we capture and the profit we keep.
//
// The race, per opportunity: whoever's order reaches the exchange first gets first access to the
// finite liquidity at the dislocated price. Liquidity decays over the opportunity's lifetime
// (the market corrects); the later arrival gets only what the leader left, if anything.
//
// All of it is configurable from the terminal, because the review turns these knobs:
//   rival_sweep [--rival-latency NS] [--your-base NS] [--window NS] [--liquidity N]
//               [--your-qty N] [--rival-qty N] [--cost PAISE] [--sweep-max NS] [--points N]
//               [--messages N] [--results PATH]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <exchange_simulator/stream_generator.hpp>
#include <trading_system/order_book.hpp>
#include <trading_system/strategy_engine.hpp>

using namespace brindco;

namespace {

struct Opp {
  std::int64_t t_ns;
  std::int64_t edge_paise;
};

// Enumerate the opportunities our own StrategyEngine fires on. The rival runs the identical
// strategy, so it contests exactly this set — differing only in WHEN it arrives.
std::vector<Opp> collect_opportunities(std::size_t messages) {
  sim::StreamSpec spec;
  spec.total_messages = messages;
  spec.burst_messages = messages / 2;

  sim::StreamGenerator gen(spec);
  OrderBook stock;
  OrderBook future;
  const StrategyConfig scfg;
  StrategyEngine strat(scfg);

  std::vector<Opp> opps;
  gen.generate([&](const proto::MdMessage& m) {
    if (m.instrument == scfg.stock) {
      stock.apply(m);
    } else {
      future.apply(m);
    }
    if (const auto sig = strat.evaluate(stock, future)) {
      opps.push_back(Opp{m.exch_ts_ns, sig->edge_paise});
    }
  });
  return opps;
}

struct Cfg {
  std::int64_t rival_latency = 50'000;   // fixed rival reaction time (ns)
  std::int64_t your_base = 292;           // OUR MEASURED tick-to-wire p50 (ns), L3; override --your-base
  std::int64_t window = 200'000;         // opportunity lifetime (ns); liquidity decays over it
  std::int64_t liquidity = 50;           // units available at the dislocated price
  std::int64_t your_qty = 10;
  std::int64_t rival_qty = 50;           // >= liquidity => winner-takes-all; smaller => winner-takes-most
  std::int64_t cost_paise = 0;           // per-unit trading cost
  std::int64_t sweep_max = 100'000;      // add artificial delay 0..sweep_max (ns) to our real latency
  int points = 41;
  std::size_t messages = 200'000;
};

// Liquidity still on offer at arrival-delay `delta` (decays linearly to 0 over the window).
double avail(std::int64_t delta, const Cfg& c) {
  if (delta >= c.window) return 0.0;
  return static_cast<double>(c.liquidity) *
         (1.0 - static_cast<double>(delta) / static_cast<double>(c.window));
}

// Units WE fill for one opportunity at our chosen latency (same for every opportunity, since
// the two latencies are fixed across the sweep point).
double your_fill(std::int64_t your_lat, const Cfg& c) {
  if (your_lat <= c.rival_latency) {  // we arrive first (ties to us)
    return std::min(static_cast<double>(c.your_qty), std::max(0.0, avail(your_lat, c)));
  }
  // rival first: it takes its size from the pool at its arrival; we get the decayed remainder.
  const double rival_take = std::min(static_cast<double>(c.rival_qty), std::max(0.0, avail(c.rival_latency, c)));
  const double leftover = avail(your_lat, c) - rival_take;
  return std::min(static_cast<double>(c.your_qty), std::max(0.0, leftover));
}

std::int64_t arg_ns(int& i, int argc, char** argv, std::int64_t def) {
  return (i + 1 < argc) ? std::strtoll(argv[++i], nullptr, 10) : def;
}

}  // namespace

int main(int argc, char** argv) {
  Cfg c;
  std::string results = "benchmarks/results/rival_sweep.csv";
  std::string label = "run";

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--label" && i + 1 < argc) label = argv[++i];
    else if (a == "--rival-latency") c.rival_latency = arg_ns(i, argc, argv, c.rival_latency);
    else if (a == "--your-base") c.your_base = arg_ns(i, argc, argv, c.your_base);
    else if (a == "--window") c.window = arg_ns(i, argc, argv, c.window);
    else if (a == "--liquidity") c.liquidity = arg_ns(i, argc, argv, c.liquidity);
    else if (a == "--your-qty") c.your_qty = arg_ns(i, argc, argv, c.your_qty);
    else if (a == "--rival-qty") c.rival_qty = arg_ns(i, argc, argv, c.rival_qty);
    else if (a == "--cost") c.cost_paise = arg_ns(i, argc, argv, c.cost_paise);
    else if (a == "--sweep-max") c.sweep_max = arg_ns(i, argc, argv, c.sweep_max);
    else if (a == "--points") c.points = static_cast<int>(arg_ns(i, argc, argv, c.points));
    else if (a == "--messages") c.messages = static_cast<std::size_t>(arg_ns(i, argc, argv, static_cast<std::int64_t>(c.messages)));
    else if (a == "--results" && i + 1 < argc) results = argv[++i];
    else if (a == "-h" || a == "--help") { std::printf("see header for options\n"); return 0; }
  }
  if (c.points < 2) c.points = 2;

  const std::vector<Opp> opps = collect_opportunities(c.messages);
  std::int64_t total_edge = 0;
  for (const auto& o : opps) total_edge += o.edge_paise;
  const double max_profit_rupees =
      static_cast<double>(c.your_qty) * static_cast<double>(total_edge) / 100.0;

  std::printf("=== 5.6 The price of a microsecond ===\n");
  std::printf("opportunities=%zu  rival_latency=%lldus  window=%lldus  liquidity=%lld  "
              "your_qty=%lld  rival_qty=%lld%s\n",
              opps.size(), static_cast<long long>(c.rival_latency / 1000),
              static_cast<long long>(c.window / 1000), static_cast<long long>(c.liquidity),
              static_cast<long long>(c.your_qty), static_cast<long long>(c.rival_qty),
              c.rival_qty >= c.liquidity ? "  (winner-takes-all)" : "  (winner-takes-most)");
  std::printf("max profit if we capture everything = Rs %.0f\n", max_profit_rupees);
  std::printf("our engine's REAL tick-to-wire = %lld ns (0 added delay); the sweep below ADDS "
              "artificial delay to that.\n\n",
              static_cast<long long>(c.your_base));
  std::printf("  added_delay(us)   your_latency(us)   delta_vs_rival(us)   capture(%%)   profit(Rs)\n");

  std::filesystem::path rp(results);
  std::error_code ec;
  if (rp.has_parent_path()) std::filesystem::create_directories(rp.parent_path(), ec);
  const bool existed = std::filesystem::exists(rp);
  std::ofstream csv(results, std::ios::app);  // append so curves for different rivals accumulate
  if (csv && !existed) {
    csv << "label,rival_latency_us,added_delay_us,your_latency_us,delta_us,capture_pct,profit_rupees\n";
  }

  const double step = static_cast<double>(c.sweep_max) / (c.points - 1);
  for (int k = 0; k < c.points; ++k) {
    const std::int64_t delay = static_cast<std::int64_t>(step * k);
    const std::int64_t your_lat = c.your_base + delay;  // our real latency + artificial delay
    const double fill = your_fill(your_lat, c);
    const double capture_pct = 100.0 * fill / static_cast<double>(c.your_qty);
    const double profit_rupees =
        fill * static_cast<double>(total_edge - c.cost_paise * static_cast<std::int64_t>(opps.size())) / 100.0;

    std::printf("  %14lld   %14lld   %+17lld   %9.1f   %10.0f%s\n",
                static_cast<long long>(delay / 1000), static_cast<long long>(your_lat / 1000),
                static_cast<long long>((your_lat - c.rival_latency) / 1000), capture_pct,
                profit_rupees, k == 0 ? "   <- our engine, no added delay" : "");
    if (csv) csv << label << ',' << (c.rival_latency / 1000) << ',' << (delay / 1000) << ','
                 << (your_lat / 1000) << ',' << ((your_lat - c.rival_latency) / 1000) << ','
                 << capture_pct << ',' << profit_rupees << '\n';
  }

  const double real_capture = 100.0 * your_fill(c.your_base, c) / static_cast<double>(c.your_qty);
  const std::int64_t headroom = c.rival_latency - c.your_base;  // delay we could add before the knee
  std::printf("\nAt our engine's REAL speed (%lld ns) vs a %lld us rival: capture %.0f%%.\n",
              static_cast<long long>(c.your_base), static_cast<long long>(c.rival_latency / 1000),
              real_capture);
  std::printf("We are %lld us AHEAD of the rival -- we could add ~%lld us of delay before we even "
              "reach the knee.\n",
              static_cast<long long>(headroom / 1000), static_cast<long long>(headroom / 1000));
  std::printf("Knee is at delta=0 (your latency == rival's). Once comfortably ahead, extra speed "
              "captures nothing more.\n");
  std::printf("Curve written to %s\n", results.c_str());
  return 0;
}
