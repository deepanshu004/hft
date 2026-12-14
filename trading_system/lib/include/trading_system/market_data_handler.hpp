#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>

#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>

namespace brindco {

// Decodes market-data messages and detects sequence gaps per channel. This is the EMSX
// "Market Data Handler". The hot, stateful part (expected sequence per channel) lives here,
// in the single writer. On a gap it reports the missing range so the recovery_manager can
// request a snapshot/retransmission over TCP 2.
class MarketDataHandler {
 public:
  enum class Status { Ok, Gap, Duplicate };

  struct Decoded {
    proto::MdMessage msg{};
    Status status = Status::Ok;
    std::uint64_t gap_from = 0;  // first missing sequence (when Gap)
    std::uint64_t gap_to = 0;    // last missing sequence (when Gap)
  };

  Decoded on_bytes(std::span<const std::byte> bytes);  // decode + sequence check
  Decoded on_message(const proto::MdMessage& m);       // in-process path (no decode)

  std::uint64_t expected_seq(ChannelId ch) const;
  void resync(ChannelId ch, std::uint64_t next_seq);   // after recovery

 private:
  Status check_sequence(const proto::MdMessage& m, std::uint64_t& from, std::uint64_t& to);

  std::unordered_map<std::uint16_t, std::uint64_t> expected_;  // channel -> next expected seq
};

}  // namespace brindco
