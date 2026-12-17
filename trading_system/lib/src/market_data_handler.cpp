#include <trading_system/market_data_handler.hpp>

#include <shared/codec/codec.hpp>

namespace brindco
{

  MarketDataHandler::Decoded MarketDataHandler::on_bytes(std::span<const std::byte> bytes)
  {
    Decoded d{};
    d.msg = codec::decode<proto::MdMessage>(bytes);
    d.status = check_sequence(d.msg, d.gap_from, d.gap_to);
    return d;
  }

  MarketDataHandler::Decoded MarketDataHandler::on_message(const proto::MdMessage &m)
  {
    Decoded d{};
    d.msg = m;
    d.status = check_sequence(d.msg, d.gap_from, d.gap_to);
    return d;
  }

  std::uint64_t MarketDataHandler::expected_seq(ChannelId ch) const
  {
    const auto it = expected_.find(ch.value);
    return it == expected_.end() ? 0 : it->second;
  }

  void MarketDataHandler::resync(ChannelId ch, std::uint64_t next_seq)
  {
    expected_[ch.value] = next_seq;
  }

  MarketDataHandler::Status MarketDataHandler::check_sequence(const proto::MdMessage &m,
                                                              std::uint64_t &from,
                                                              std::uint64_t &to)
  {
    std::uint64_t &exp = expected_[m.channel.value];
    const std::uint64_t seq = m.seq.value;

    if (exp == 0)
    { // first message seen on this channel
      exp = seq + 1;
      return Status::Ok;
    }
    if (seq == exp)
    {
      ++exp;
      return Status::Ok;
    }
    if (seq > exp)
    { // missed [exp, seq-1]
      from = exp;
      to = seq - 1;
      exp = seq + 1;
      return Status::Gap;
    }
    return Status::Duplicate; // seq < exp: old or duplicated; do not advance
  }

} // namespace brindco
