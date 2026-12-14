#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <shared/types/ids.hpp>

namespace brindco {

// Tracks which orders were sent but never reached a terminal/acknowledged state — the
// dangerous in-flight set. After replaying the journal on restart, in_flight() lists the
// orders whose true state must be resolved by querying the exchange (TCP 2) before any blind
// resend. (The query/resolve step itself is wired in Phase 4.)
class RecoveryManager {
 public:
  void note_sent(ClOrdId id) { state_[id.value] = true; }
  void note_terminal(ClOrdId id) { state_[id.value] = false; }
  void clear() { state_.clear(); }

  std::vector<ClOrdId> in_flight() const;
  std::size_t in_flight_count() const;

 private:
  std::unordered_map<std::uint64_t, bool> state_;  // clordid -> sent-but-unresolved
};

}  // namespace brindco
