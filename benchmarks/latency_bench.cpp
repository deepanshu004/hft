// 5.5 - tick-to-trade latency on Driver 1 (full-speed, 1M messages, risk in the path).
// Runs two durability modes back to back on the same machine:
//   sync : FileJournal, F_FULLFSYNC (flush to platter) -- correctness-first baseline
//   L1   : AsyncJournal, group commit + background fsync -- durable-before-send, batched
// Reproduces from one command (make bench).
//
// Results are appended to a CSV (default benchmarks/results/latency.csv) so an optimized build
// can be compared against earlier runs. Each run is tagged with --label; after printing its
// tables the bench prints a per-stage delta against the previous run (or --baseline <label>).
//
//   latency_bench [--label NAME] [--baseline LABEL] [--results PATH]
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <deterministic_sim/harness.hpp>
#include <telemetry/stage_timers.hpp>

using namespace brindco;

namespace {
double ms(std::uint64_t ns) { return static_cast<double>(ns) / 1e6; }

void row(const char* name, Histogram& h) {
  std::printf("  %-14s  n=%-9zu  p50=%9llu  p99=%10llu  p99.9=%10llu  max=%12llu\n", name,
              h.count(), static_cast<unsigned long long>(h.p50()),
              static_cast<unsigned long long>(h.p99()),
              static_cast<unsigned long long>(h.p999()),
              static_cast<unsigned long long>(h.max()));
}

StageTimers run(bool async, const char* journal_path, driver::RunResult& out) {
  driver::HarnessConfig cfg;
  cfg.measure_latency = true;
  cfg.async_journal = async;
  cfg.journal_path = journal_path;
  std::remove(journal_path);
  driver::Harness h(cfg);
  out = h.run();
  StageTimers t = std::move(h.engine().stage_timers());
  std::remove(journal_path);
  return t;
}

// ---- results persistence ----------------------------------------------------
struct Stat {
  std::uint64_t n = 0, p50 = 0, p99 = 0, p999 = 0, max = 0;
};
using RunStats = std::map<std::string, Stat>;  // key = "<mode>/<stage>"

constexpr std::array<const char*, 7> kStages = {"feed_decode", "book_update", "strategy", "risk",
                                                "journal_write", "order_send", "tick_to_trade"};

void collect(RunStats& out, const char* mode, StageTimers& t) {
  Histogram* hs[7] = {&t.feed_decode, &t.book_update, &t.strategy,     &t.risk,
                      &t.journal_write, &t.order_send, &t.tick_to_trade};
  for (std::size_t i = 0; i < kStages.size(); ++i) {
    Stat s;
    s.n = hs[i]->count();
    s.p50 = hs[i]->p50();
    s.p99 = hs[i]->p99();
    s.p999 = hs[i]->p999();
    s.max = hs[i]->max();
    out[std::string(mode) + "/" + kStages[i]] = s;
  }
}

std::string sanitize(const char* in) {
  std::string s(in);
  for (char& c : s)
    if (c == ',' || c == '\n' || c == '\r') c = '_';
  return s;
}

std::string timestamp_now() {
  const std::time_t tt = std::time(nullptr);
  std::tm tmv{};
  localtime_r(&tt, &tmv);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tmv);
  return std::string(buf);
}

void append_csv(const std::string& path, const std::string& stamp, const std::string& label,
                const RunStats& stats) {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path p(path);
  if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
  const bool existed = fs::exists(p);
  std::ofstream out(path, std::ios::app);
  if (!out) {
    std::fprintf(stderr, "latency_bench: cannot write results file %s\n", path.c_str());
    return;
  }
  if (!existed) out << "timestamp,label,mode,stage,n,p50_ns,p99_ns,p999_ns,max_ns\n";
  for (const auto& [key, s] : stats) {
    const std::size_t slash = key.find('/');
    const std::string mode = key.substr(0, slash);
    const std::string stage = key.substr(slash + 1);
    out << stamp << ',' << label << ',' << mode << ',' << stage << ',' << s.n << ',' << s.p50 << ','
        << s.p99 << ',' << s.p999 << ',' << s.max << '\n';
  }
}

// Load the stats of a prior run: the latest one if `want` is empty, otherwise the latest whose
// label == want. Returns an empty map when there is no such run.
RunStats load_baseline(const std::string& path, const std::string& want, std::string& out_label,
                       std::string& out_stamp) {
  std::ifstream in(path);
  if (!in) return {};

  std::vector<std::string> order;  // run ids (stamp|label) in first-seen order
  std::map<std::string, RunStats> by_run;
  std::map<std::string, std::string> label_of, stamp_of;

  std::string line;
  bool header = true;
  while (std::getline(in, line)) {
    if (header) { header = false; continue; }
    if (line.empty()) continue;

    std::array<std::string, 9> f;
    std::size_t start = 0;
    bool ok = true;
    for (std::size_t i = 0; i < 9; ++i) {
      if (i < 8) {
        const std::size_t comma = line.find(',', start);
        if (comma == std::string::npos) { ok = false; break; }
        f[i] = line.substr(start, comma - start);
        start = comma + 1;
      } else {
        f[i] = line.substr(start);
      }
    }
    if (!ok) continue;

    const std::string runid = f[0] + "|" + f[1];
    if (by_run.find(runid) == by_run.end()) {
      order.push_back(runid);
      label_of[runid] = f[1];
      stamp_of[runid] = f[0];
    }
    Stat s;
    s.n = std::strtoull(f[4].c_str(), nullptr, 10);
    s.p50 = std::strtoull(f[5].c_str(), nullptr, 10);
    s.p99 = std::strtoull(f[6].c_str(), nullptr, 10);
    s.p999 = std::strtoull(f[7].c_str(), nullptr, 10);
    s.max = std::strtoull(f[8].c_str(), nullptr, 10);
    by_run[runid][f[2] + "/" + f[3]] = s;
  }

  std::string target;
  if (want.empty()) {
    if (!order.empty()) target = order.back();
  } else {
    for (auto it = order.rbegin(); it != order.rend(); ++it)
      if (label_of[*it] == want) { target = *it; break; }
  }
  if (target.empty()) return {};
  out_label = label_of[target];
  out_stamp = stamp_of[target];
  return by_run[target];
}

std::string pct_delta(std::uint64_t base, std::uint64_t cur) {
  if (base == 0) return "n/a";
  const double d =
      (static_cast<double>(cur) - static_cast<double>(base)) / static_cast<double>(base) * 100.0;
  char b[24];
  std::snprintf(b, sizeof(b), "%+.1f%%", d);
  return std::string(b);
}

void compare_row(const char* label, const RunStats& base, const RunStats& cur, const std::string& key,
                 bool tail) {
  const auto cit = cur.find(key);
  if (cit == cur.end()) return;
  const std::uint64_t cv = tail ? cit->second.p999 : cit->second.p50;
  const auto bit = base.find(key);
  if (bit == base.end()) {
    std::printf("  %-28s %14s %14llu %10s\n", label, "-", static_cast<unsigned long long>(cv),
                "new");
    return;
  }
  const std::uint64_t bv = tail ? bit->second.p999 : bit->second.p50;
  std::printf("  %-28s %14llu %14llu %10s\n", label, static_cast<unsigned long long>(bv),
              static_cast<unsigned long long>(cv), pct_delta(bv, cv).c_str());
}

void print_usage() {
  std::printf(
      "Usage: latency_bench [--label NAME] [--baseline LABEL] [--results PATH]\n"
      "  --label NAME      tag this run in the results CSV (default: run)\n"
      "  --baseline LABEL  compare against the latest run with this label (default: previous run)\n"
      "  --results PATH    results CSV to append/compare (default: benchmarks/results/latency.csv)\n");
}
}  // namespace

int main(int argc, char** argv) {
  std::string label = "run";
  std::string baseline_want;
  std::string results_path = "benchmarks/results/latency.csv";

  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "-h" || a == "--help") { print_usage(); return 0; }
    else if (a == "--label" && i + 1 < argc) { label = sanitize(argv[++i]); }
    else if (a == "--baseline" && i + 1 < argc) { baseline_want = sanitize(argv[++i]); }
    else if (a == "--results" && i + 1 < argc) { results_path = argv[++i]; }
    else {
      std::fprintf(stderr, "latency_bench: unknown argument '%s' (try --help)\n", argv[i]);
      return 2;
    }
  }

  // Load the comparison baseline BEFORE this run is appended, so "previous" is the prior run.
  std::string base_label, base_stamp;
  const RunStats base = load_baseline(results_path, baseline_want, base_label, base_stamp);

  driver::RunResult rs{};
  driver::RunResult ra{};
  StageTimers ts = run(/*async=*/false, "lat_sync.journal", rs);
  StageTimers ta = run(/*async=*/true, "lat_async.journal", ra);

  std::printf("=== 5.5 / L1 tick-to-trade latency (Driver 1, 1M messages) ===\n");
  std::printf("recorded Round 0 baseline (per-leg F_FULLFSYNC): tick_to_trade p50 = 7.66 ms\n");
  std::printf("messages=%zu  opportunities=%zu  orders_sent=%zu\n\n", ra.messages, ra.opportunities,
              ra.orders_sent);

  std::printf("                         sync (F_FULLFSYNC)      L1 (group-commit fsync)\n");
  std::printf("  durability barrier     p50 = %8.3f ms        p50 = %8.3f ms\n",
              ms(ts.journal_write.p50()), ms(ta.journal_write.p50()));
  std::printf("  tick_to_trade          p50 = %8.3f ms        p50 = %8.3f ms\n",
              ms(ts.tick_to_trade.p50()), ms(ta.tick_to_trade.p50()));
  std::printf("  tick_to_trade          p99.9=%8.3f ms        p99.9=%8.3f ms\n\n",
              ms(ts.tick_to_trade.p999()), ms(ta.tick_to_trade.p999()));

  std::printf("--- L1 per-stage (nanoseconds) ---\n");
  row("feed_decode", ta.feed_decode);
  row("book_update", ta.book_update);
  row("strategy", ta.strategy);
  row("risk", ta.risk);
  row("journal_write", ta.journal_write);
  row("order_send", ta.order_send);
  std::printf("  %s\n", "----------------------------------------------------------------------");
  row("tick_to_trade", ta.tick_to_trade);

  const std::uint64_t compute = ta.feed_decode.p50() + ta.book_update.p50() + ta.strategy.p50() +
                                ta.risk.p50() + ta.order_send.p50();
  std::printf("\ncompute path p50 (decode+book+strategy+risk+send, excl. durability) = %llu ns\n",
              static_cast<unsigned long long>(compute));
  std::printf("-> this is the floor L2/L3 attack; tick-to-trade above it is the durability cost.\n");

  // Snapshot this run's stats and compare against the baseline.
  RunStats cur;
  collect(cur, "sync", ts);
  collect(cur, "L1", ta);

  std::printf("\n--- comparison (this run \"%s\") ---\n", label.c_str());
  if (base.empty()) {
    std::printf("  no prior run on record%s; this run becomes the baseline.\n",
                baseline_want.empty() ? "" : " for that label");
  } else {
    std::printf("  baseline: \"%s\" (%s)\n", base_label.c_str(), base_stamp.c_str());
    std::printf("  %-28s %14s %14s %10s\n", "metric", "baseline", "current", "delta");
    compare_row("L1 feed_decode   p50", base, cur, "L1/feed_decode", false);
    compare_row("L1 book_update   p50", base, cur, "L1/book_update", false);
    compare_row("L1 strategy      p50", base, cur, "L1/strategy", false);
    compare_row("L1 risk          p50", base, cur, "L1/risk", false);
    compare_row("L1 order_send    p50", base, cur, "L1/order_send", false);
    compare_row("L1 journal_write p50", base, cur, "L1/journal_write", false);
    compare_row("L1 tick_to_trade p50", base, cur, "L1/tick_to_trade", false);
    compare_row("L1 tick_to_trade p99.9", base, cur, "L1/tick_to_trade", true);
    compare_row("sync tick_to_trade p50", base, cur, "sync/tick_to_trade", false);
  }

  const std::string stamp = timestamp_now();
  append_csv(results_path, stamp, label, cur);
  std::printf("\nresults appended to %s  (run \"%s\" @ %s)\n", results_path.c_str(), label.c_str(),
              stamp.c_str());
  return 0;
}
