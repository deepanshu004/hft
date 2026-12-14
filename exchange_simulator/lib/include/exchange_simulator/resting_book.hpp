#pragma once
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

namespace brindco::sim {

struct RestingOrder {
  OrderId id{};
  Side side{};
  Price price{};
  Qty qty{};
};

struct Fill {
  OrderId resting_id{};
  Price price{};        // trade executes at the resting (passive) price
  Qty qty{};
  Side aggressor_side{};
};

// The exchange's own order book (market-by-order) for one instrument: resting limit orders
// with strict price-time priority. Deliberately a std::map/std::list structure — the
// simulator is ground truth, not the latency-critical path, so clarity wins over speed here.
class RestingBook {
 public:
  // Insert a resting order. Fails on a duplicate id or non-positive qty.
  bool add(OrderId id, Side side, Price price, Qty qty);
  // Remove a resting order by id.
  bool cancel(OrderId id);
  // Change quantity in place (keeps time priority). new_qty <= 0 cancels the order.
  bool modify(OrderId id, Qty new_qty);
  // Reduce quantity by `by` (a trade). Removes the order if it reaches zero.
  bool reduce(OrderId id, Qty by);

  std::optional<Price> best_bid() const;
  std::optional<Price> best_ask() const;
  Qty qty_at(Side side, Price price) const;

  std::optional<RestingOrder> get(OrderId id) const;  // look up a resting order by id
  std::optional<RestingOrder> top(Side side) const;   // front order at the best level

  std::size_t depth(Side side) const;  // number of distinct price levels on a side
  std::size_t live_orders() const { return index_.size(); }
  bool contains(OrderId id) const { return index_.find(id.value) != index_.end(); }

  // Match an aggressive incoming order against the opposite side (price-time priority).
  // Fills are appended to `fills`; returns the unfilled remainder.
  Qty match(Side aggressor, Price limit, Qty qty, std::vector<Fill>& fills);

  // Consistency check for tests. True when all invariants hold.
  bool verify() const;

 private:
  struct Level {
    std::list<RestingOrder> orders;  // time priority: front = oldest
    Qty total{};
  };

  struct Locator {
    Side side{};
    std::int64_t price_key{};
    std::list<RestingOrder>::iterator it{};
  };

  // Both maps keyed ascending by price (paise):
  //   best bid = rbegin(bids_)   (highest buy)
  //   best ask = begin(asks_)    (lowest sell)
  std::map<std::int64_t, Level> bids_;
  std::map<std::int64_t, Level> asks_;
  std::unordered_map<std::uint64_t, Locator> index_;

  std::map<std::int64_t, Level>& book_for(Side s) { return s == Side::Buy ? bids_ : asks_; }
  const std::map<std::int64_t, Level>& book_for(Side s) const {
    return s == Side::Buy ? bids_ : asks_;
  }
};

}  // namespace brindco::sim
