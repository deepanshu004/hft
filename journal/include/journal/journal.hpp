#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace brindco {

// One record in the append-only event log. In the engine, the payload is a serialized
// domain event; here it is opaque bytes so the journal has no dependency on the event set.
struct JournalRecord {
  std::uint64_t seq{};          // monotonic record sequence
  std::int64_t timestamp_ns{};  // when the engine produced it
  std::uint16_t type{};         // event-type tag (meaningful to the engine, not the journal)
  std::vector<std::byte> payload;
};

// The append-only event store. append() is buffered (cheap); sync() makes everything
// written so far durable (fsync). The exactly-once write-ahead rule lives in the engine:
// it calls sync() before any externally-visible side effect (an order leaving the gateway).
class Journal {
 public:
  virtual ~Journal() = default;
  virtual void append(const JournalRecord& rec) = 0;
  virtual void sync() = 0;
};

}  // namespace brindco
