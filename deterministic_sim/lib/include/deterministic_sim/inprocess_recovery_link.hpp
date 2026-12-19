#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>
#include <trading_system/ports/recovery_link.hpp>

namespace brindco::driver {

// Driver 1 recovery adapter — the deterministic counterpart of TCP 2. The authoritative harness
// holds the entire seeded stream, so a retransmission is just a slice of it. The standard stream
// is contiguous and 1-based (sequence s lives at index s-1), exactly as the harness itself indexes
// it. No sockets; the engine's recovery path is therefore exercised identically to Driver 2.
class InProcessRecoveryLink : public RecoveryLink {
 public:
  explicit InProcessRecoveryLink(const std::vector<proto::MdMessage>& stream) : stream_(stream) {}

  std::vector<proto::MdMessage> request(ChannelId /*channel*/, std::uint64_t from,
                                        std::uint64_t to) override {
    std::vector<proto::MdMessage> out;
    for (std::uint64_t s = from; s <= to && s >= 1 && s <= stream_.size(); ++s)
      out.push_back(stream_[static_cast<std::size_t>(s - 1)]);
    served_ += out.size();
    return out;
  }

  std::size_t served() const { return served_; }

 private:
  const std::vector<proto::MdMessage>& stream_;
  std::size_t served_ = 0;
};

}  // namespace brindco::driver
