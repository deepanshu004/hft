#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace brindco {

// One record in the append-only event log. In the engine the payload is a serialized domain
// event; here it is opaque bytes so the journal has no dependency on the event set.
struct JournalRecord {
  std::uint64_t seq{};          // the engine's own event sequence
  std::int64_t timestamp_ns{};  // when the engine produced it
  std::uint16_t type{};         // event-type tag (meaningful to the engine, not the journal)
  std::vector<std::byte> payload;
};

// The append-only event store.
//
//   seq = append(rec)      // enqueue a record for durable storage; returns its durability seq
//   wait_durable(seq)      // block until every record up to `seq` is durable on stable storage
//
// The exactly-once write-ahead rule lives in the engine: before any externally-visible side
// effect (an order leaving the gateway) it appends OrderSent and then wait_durable()s past it.
// Splitting append from wait_durable is what lets a group-commit implementation batch many
// records into one fsync while still guaranteeing durable-before-send.
class Journal {
 public:
  virtual ~Journal() = default;
  virtual std::uint64_t append(const JournalRecord& rec) = 0;
  virtual void wait_durable(std::uint64_t seq) = 0;
};

}  // namespace brindco
