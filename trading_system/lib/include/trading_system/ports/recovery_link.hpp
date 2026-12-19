#pragma once
#include <cstdint>
#include <vector>

#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>

namespace brindco {

// Port: the engine's reliable recovery channel (TCP 2 in Driver 2, in-process in Driver 1).
//
// When the MarketDataHandler reports a sequence gap, the engine ORCHESTRATES recovery: it asks
// this port to retransmit the missing range and then backfills the book itself. The adapter owns
// only the mechanics (the socket / the stored stream) and returns the messages in sequence order.
// Returning fewer than requested signals an incomplete recovery, which keeps the affected feed
// marked out-of-sync so the engine does not trade on a book it knows has a hole.
//
// This is the `recovery_link` seam named in docs/ARCHITECTURE.md — the engine core depends only on
// this interface, never on sockets or on the exchange simulator.
class RecoveryLink {
 public:
  virtual ~RecoveryLink() = default;

  // Retransmit market-data [from_seq, to_seq] (inclusive) on `channel`, in sequence order.
  virtual std::vector<proto::MdMessage> request(ChannelId channel, std::uint64_t from_seq,
                                                std::uint64_t to_seq) = 0;
};

}  // namespace brindco
