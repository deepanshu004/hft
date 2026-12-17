#include <trading_system/recovery_manager.hpp>

namespace brindco
{

  std::vector<ClOrdId> RecoveryManager::in_flight() const
  {
    std::vector<ClOrdId> out;
    for (const auto &kv : state_)
    {
      if (kv.second)
        out.push_back(ClOrdId{kv.first});
    }
    return out;
  }

  std::size_t RecoveryManager::in_flight_count() const
  {
    std::size_t n = 0;
    for (const auto &kv : state_)
    {
      if (kv.second)
        ++n;
    }
    return n;
  }

} // namespace brindco
