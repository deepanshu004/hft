#pragma once
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>

#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

namespace brindco {

// The engine's reconstructed view of one instrument's book, folded from the market-data
// stream (add / modify / cancel / trade). A projection in the event-sourced sense.
//
// Baseline std::map/std::list implementation — Phase 6 (L2) replaces it with a flat,
// cache-friendly structure. Keeping the interface narrow is what makes that swap local.
// Operations referencing an unknown order id are tolerated as no-ops (a dropped Add under
// fault injection can orphan a later Modify/Cancel/Trade until recovery resyncs).
class OrderBook {
 public:
  void apply(const proto::MdMessage& m);

  std::optional<Price> best_bid() const;
  std::optional<Price> best_ask() const;
  Qty qty_at(Side side, Price price) const;
  std::size_t depth(Side side) const;
  std::size_t live_orders() const { return index_.size(); }

  bool verify() const;

 private:
  struct Entry {
    OrderId id{};
    Side side{};
    Price price{};
    Qty qty{};
  };
  struct Level {
    std::list<Entry> orders;
    Qty total{};
  };
  struct Locator {
    Side side{};
    std::int64_t price_key{};
    std::list<Entry>::iterator it{};
  };

  void do_add(OrderId id, Side side, Price price, Qty qty);
  void do_remove(OrderId id);
  void do_set_qty(OrderId id, Qty qty);
  void do_reduce(OrderId id, Qty by);

  std::map<std::int64_t, Level> bids_;
  std::map<std::int64_t, Level> asks_;
  std::unordered_map<std::uint64_t, Locator> index_;

  std::map<std::int64_t, Level>& book_for(Side s) { return s == Side::Buy ? bids_ : asks_; }
  const std::map<std::int64_t, Level>& book_for(Side s) const {
    return s == Side::Buy ? bids_ : asks_;
  }
};

}  // namespace brindco
