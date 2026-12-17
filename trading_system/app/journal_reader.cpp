// journal_reader - a read-only decoder for the engine's binary event journal.
//
// The journal is an append-only log of EngineEvents written by AsyncJournal/FileJournal with the
// framing  [u64 seq][i64 ts][u16 type][u32 len][payload].  This tool opens it O_RDONLY (it can
// never modify the journal) and prints each record in human-readable form, so the event log can
// be eyeballed, audited, or diffed without a hex editor.
//
// It deliberately reuses the one canonical decoder, FileJournal::replay(), and the real
// EngineEvent struct, so the on-disk format stays defined in exactly one place and this tool can
// never drift from what recovery actually reads.
//
//   journal_reader [path] [--summary] [--type NAME] [--clordid N] [--instrument N]
//
// Default path: emsx_client.journal
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>

#include <journal/file_journal.hpp>
#include <trading_system/engine_event.hpp>

using namespace brindco;

namespace {

const char* type_name(EventType t) {
  switch (t) {
    case EventType::OrderCreated: return "OrderCreated";
    case EventType::OrderRiskRejected: return "OrderRiskRejected";
    case EventType::OrderSent: return "OrderSent";
    case EventType::OrderAcked: return "OrderAcked";
    case EventType::OrderFilled: return "OrderFilled";
    case EventType::OrderCanceled: return "OrderCanceled";
    case EventType::OrderRejectedByExchange: return "OrderRejectedByExchange";
    case EventType::KillActivated: return "KillActivated";
    case EventType::KillDeactivated: return "KillDeactivated";
    case EventType::LimitChanged: return "LimitChanged";
  }
  return "Unknown";
}

// Accepts an event-type name (case-insensitive, e.g. "orderfilled") or a raw number.
bool parse_type(std::string_view s, std::uint16_t& out) {
  std::string lo(s);
  for (char& c : lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  for (std::uint16_t v = 1; v <= 10; ++v) {
    std::string name = type_name(static_cast<EventType>(v));
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (name == lo) { out = v; return true; }
  }
  if (!s.empty() && std::isdigit(static_cast<unsigned char>(s[0]))) {
    out = static_cast<std::uint16_t>(std::atoi(std::string(s).c_str()));
    return true;
  }
  return false;
}

const char* side_name(std::uint8_t s) { return s == 0 ? "BUY" : "SELL"; }

void print_help() {
  std::printf(
      "Usage: journal_reader [path] [options]\n"
      "  Read-only decoder for the engine event journal (default path: emsx_client.journal).\n\n"
      "Options:\n"
      "  --summary            print a tally of records by event type (with the per-record lines)\n"
      "  --type NAME|N        only records of this event type (e.g. --type OrderFilled)\n"
      "  --clordid N          only records for this client order id\n"
      "  --instrument N       only records for this instrument id\n"
      "  -h, --help           show this help\n");
}

}  // namespace

int main(int argc, char** argv) {
  std::string path = "emsx_client.journal";
  bool summary = false;
  bool have_type = false, have_clordid = false, have_instrument = false;
  std::uint16_t want_type = 0;
  std::uint64_t want_clordid = 0;
  std::uint32_t want_instrument = 0;

  for (int i = 1; i < argc; ++i) {
    std::string_view a = argv[i];
    if (a == "-h" || a == "--help") { print_help(); return 0; }
    else if (a == "--summary") { summary = true; }
    else if (a == "--type" && i + 1 < argc) {
      if (!parse_type(argv[++i], want_type)) {
        std::fprintf(stderr, "journal_reader: unknown event type '%s'\n", argv[i]);
        return 2;
      }
      have_type = true;
    }
    else if (a == "--clordid" && i + 1 < argc) {
      want_clordid = std::strtoull(argv[++i], nullptr, 10); have_clordid = true;
    }
    else if (a == "--instrument" && i + 1 < argc) {
      want_instrument = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
      have_instrument = true;
    }
    else if (!a.empty() && a[0] == '-') {
      std::fprintf(stderr, "journal_reader: unknown option '%s' (try --help)\n", argv[i]);
      return 2;
    }
    else {
      path = a;  // positional: the journal path
    }
  }

  std::unordered_map<std::uint16_t, std::uint64_t> tally;
  std::uint64_t total = 0, shown = 0;
  std::size_t idx = 0;

  auto on_record = [&](const JournalRecord& rec) {
    ++total;
    tally[rec.type] += 1;

    EngineEvent ev{};
    const bool ok = rec.payload.size() == sizeof(EngineEvent);
    if (ok) std::memcpy(&ev, rec.payload.data(), sizeof(EngineEvent));

    const std::size_t this_idx = idx++;

    // Apply filters.
    if (have_type && rec.type != want_type) return;
    if (have_clordid && (!ok || ev.clordid != want_clordid)) return;
    if (have_instrument && (!ok || ev.instrument != want_instrument)) return;
    ++shown;

    if (!ok) {
      std::printf("#%-7zu seq=%-8llu type=%-18s <payload %zu bytes, not an EngineEvent>\n",
                  this_idx, static_cast<unsigned long long>(rec.seq),
                  type_name(static_cast<EventType>(rec.type)), rec.payload.size());
      return;
    }

    // Core columns, then only the fields that are meaningful for this event type.
    std::printf("#%-7zu seq=%-8llu ts=%-20lld %-23s inst=%u side=%-4s clordid=%llu",
                this_idx, static_cast<unsigned long long>(rec.seq),
                static_cast<long long>(ev.ts), type_name(ev.type), ev.instrument,
                side_name(ev.side), static_cast<unsigned long long>(ev.clordid));

    switch (ev.type) {
      case EventType::OrderCreated:
      case EventType::OrderSent:
      case EventType::OrderFilled:
        std::printf(" px=%lld qty=%lld", static_cast<long long>(ev.price),
                    static_cast<long long>(ev.qty));
        break;
      case EventType::OrderAcked:
        std::printf(" exch_order=%llu", static_cast<unsigned long long>(ev.exch_order));
        break;
      case EventType::OrderRiskRejected:
        std::printf(" reason=%u", ev.reason);
        break;
      default:
        break;  // Canceled / RejectedByExchange / Kill* / LimitChanged: core columns are enough
    }
    std::printf("\n");
  };

  bool truncated = false;
  try {
    FileJournal::replay(path, on_record);
  } catch (const std::exception& e) {
    // A crash can leave a half-written final record. Everything before it was already printed;
    // report the torn tail instead of aborting, since inspecting a crashed journal is the point.
    if (total > 0) {
      truncated = true;
    } else {
      std::fprintf(stderr, "journal_reader: %s\n", e.what());
      return 1;
    }
  }

  if (summary || have_type || have_clordid || have_instrument) {
    std::printf("---\n");
    std::printf("records: %llu total", static_cast<unsigned long long>(total));
    if (shown != total) std::printf(", %llu shown", static_cast<unsigned long long>(shown));
    std::printf("\n");
  }
  if (summary) {
    for (std::uint16_t v = 1; v <= 10; ++v) {
      auto it = tally.find(v);
      if (it != tally.end())
        std::printf("  %-23s %llu\n", type_name(static_cast<EventType>(v)),
                    static_cast<unsigned long long>(it->second));
    }
  }
  if (truncated) {
    std::fprintf(stderr,
                 "journal_reader: note: journal ends in a torn/truncated record "
                 "(%llu intact records read)\n",
                 static_cast<unsigned long long>(total));
  }
  return 0;
}
