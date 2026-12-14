#pragma once
#include <cstdint>

#include <exchange_simulator/matching_engine.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>
#include <trading_system/trading_engine.hpp>

namespace brindco::test {

inline proto::MdMessage md_add(InstrumentId inst, Side s, std::uint64_t oid, std::int64_t px,
                               std::int64_t qty, std::uint64_t seq) {
  proto::MdMessage m{};
  m.channel = ChannelId{1};
  m.seq = SeqNum{seq};
  m.instrument = inst;
  m.type = proto::MdType::Add;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  m.qty = Qty{qty};
  return m;
}

inline proto::MdMessage md_cancel(InstrumentId inst, Side s, std::uint64_t oid, std::int64_t px,
                                  std::uint64_t seq) {
  proto::MdMessage m{};
  m.channel = ChannelId{1};
  m.seq = SeqNum{seq};
  m.instrument = inst;
  m.type = proto::MdType::Cancel;
  m.side = s;
  m.book_order = OrderId{oid};
  m.price = Price{px};
  return m;
}

// Seed the exchange with resting liquidity so the arbitrage legs can fill:
// a stock ask at 250005 (buy-stock fills) and a future bid at `fut_bid` (sell-future fills).
inline void seed_liquidity(sim::MatchingEngine& me, InstrumentId stk, InstrumentId fut,
                           std::int64_t fut_bid = 250700) {
  me.book(stk).add(OrderId{900001}, Side::Sell, Price{250005}, Qty{100000});
  me.book(fut).add(OrderId{900002}, Side::Buy, Price{fut_bid}, Qty{100000});
}

// Feed four market-data adds that establish a two-sided stock book and a future dislocated
// "rich" (bid at fut_bid), which fires the strategy: sell future @ fut_bid, buy stock @ 250005.
// Order ids used: oid, oid+1 (stock), oid+2, oid+3 (future); advances oid and seq.
inline void feed_rich_arb(TradingEngine& eng, InstrumentId stk, InstrumentId fut,
                          std::uint64_t& seq, std::uint64_t& oid, std::int64_t fut_bid = 250700) {
  eng.on_market_data(md_add(stk, Side::Buy, oid++, 249995, 100, seq++));
  eng.on_market_data(md_add(stk, Side::Sell, oid++, 250005, 100, seq++));
  eng.on_market_data(md_add(fut, Side::Buy, oid++, fut_bid, 100, seq++));
  eng.on_market_data(md_add(fut, Side::Sell, oid++, fut_bid + 5, 100, seq++));
}

}  // namespace brindco::test
