#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include <exchange_simulator/resting_book.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>

namespace brindco::sim {

// The exchange's order-entry side: accepts orders, matches against the per-instrument book,
// and returns acknowledgements and execution reports. Standalone for now; Phase 3 wires it
// over the same instrument books the stream generator drives.
class MatchingEngine {
 public:
  // Process one order message; returns the reports it produces, in order.
  std::vector<proto::ReportMessage> submit(const proto::OrderMessage& order);

  RestingBook& book(InstrumentId id) { return books_[id.value]; }
  std::size_t live_order_count() const;

 private:
  std::vector<proto::ReportMessage> on_new(const proto::OrderMessage& o);
  std::vector<proto::ReportMessage> on_cancel(const proto::OrderMessage& o);

  struct OrderRef {
    InstrumentId instrument{};
    OrderId exch_order{};
  };

  std::unordered_map<std::uint32_t, RestingBook> books_;   // instrument id -> book
  std::unordered_map<std::uint64_t, OrderRef> by_clordid_;  // clordid -> resting order
  std::uint64_t next_exch_order_ = 1;
};

}  // namespace brindco::sim
