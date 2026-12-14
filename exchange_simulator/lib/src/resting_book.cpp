#include <exchange_simulator/resting_book.hpp>

#include <algorithm>
#include <iterator>

namespace brindco::sim {

bool RestingBook::add(OrderId id, Side side, Price price, Qty qty) {
  if (qty.value <= 0) return false;
  if (index_.find(id.value) != index_.end()) return false;
  auto& book = book_for(side);
  Level& lvl = book[price.paise];
  lvl.orders.push_back(RestingOrder{id, side, price, qty});
  lvl.total += qty;
  index_.emplace(id.value, Locator{side, price.paise, std::prev(lvl.orders.end())});
  return true;
}

bool RestingBook::cancel(OrderId id) {
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return false;
  const Locator loc = idx->second;
  auto& book = book_for(loc.side);
  const auto lvlit = book.find(loc.price_key);
  Level& lvl = lvlit->second;
  lvl.total -= loc.it->qty;
  lvl.orders.erase(loc.it);
  if (lvl.orders.empty()) book.erase(lvlit);
  index_.erase(idx);
  return true;
}

bool RestingBook::modify(OrderId id, Qty new_qty) {
  if (new_qty.value <= 0) return cancel(id);
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return false;
  const Locator& loc = idx->second;
  Level& lvl = book_for(loc.side).find(loc.price_key)->second;
  lvl.total += Qty{new_qty.value - loc.it->qty.value};
  loc.it->qty = new_qty;
  return true;
}

bool RestingBook::reduce(OrderId id, Qty by) {
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return false;
  const std::int64_t remaining = idx->second.it->qty.value - by.value;
  if (remaining <= 0) {
    cancel(id);
    return true;
  }
  const Locator& loc = idx->second;
  Level& lvl = book_for(loc.side).find(loc.price_key)->second;
  lvl.total += Qty{-by.value};
  loc.it->qty = Qty{remaining};
  return true;
}

std::optional<Price> RestingBook::best_bid() const {
  if (bids_.empty()) return std::nullopt;
  return Price{bids_.rbegin()->first};
}

std::optional<Price> RestingBook::best_ask() const {
  if (asks_.empty()) return std::nullopt;
  return Price{asks_.begin()->first};
}

Qty RestingBook::qty_at(Side side, Price price) const {
  const auto& book = book_for(side);
  const auto it = book.find(price.paise);
  return it == book.end() ? Qty{0} : it->second.total;
}

std::size_t RestingBook::depth(Side side) const { return book_for(side).size(); }

std::optional<RestingOrder> RestingBook::get(OrderId id) const {
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return std::nullopt;
  return *idx->second.it;
}

std::optional<RestingOrder> RestingBook::top(Side side) const {
  const auto& book = book_for(side);
  if (book.empty()) return std::nullopt;
  if (side == Side::Buy) return book.rbegin()->second.orders.front();
  return book.begin()->second.orders.front();
}

Qty RestingBook::match(Side aggressor, Price limit, Qty qty, std::vector<Fill>& fills) {
  Qty remaining = qty;

  if (aggressor == Side::Buy) {
    // Cross against asks, cheapest first, while the ask price is within the limit.
    while (remaining.value > 0 && !asks_.empty()) {
      const auto lvlit = asks_.begin();
      if (lvlit->first > limit.paise) break;
      Level& lvl = lvlit->second;
      while (remaining.value > 0 && !lvl.orders.empty()) {
        RestingOrder& ro = lvl.orders.front();
        const Qty traded{std::min(remaining.value, ro.qty.value)};
        fills.push_back(Fill{ro.id, Price{lvlit->first}, traded, aggressor});
        ro.qty -= traded;
        lvl.total -= traded;
        remaining -= traded;
        if (ro.qty.value == 0) {
          index_.erase(ro.id.value);
          lvl.orders.pop_front();
        }
      }
      if (lvl.orders.empty()) asks_.erase(lvlit);
    }
  } else {
    // Cross against bids, highest first, while the bid price is within the limit.
    while (remaining.value > 0 && !bids_.empty()) {
      const auto lvlit = std::prev(bids_.end());
      if (lvlit->first < limit.paise) break;
      Level& lvl = lvlit->second;
      while (remaining.value > 0 && !lvl.orders.empty()) {
        RestingOrder& ro = lvl.orders.front();
        const Qty traded{std::min(remaining.value, ro.qty.value)};
        fills.push_back(Fill{ro.id, Price{lvlit->first}, traded, aggressor});
        ro.qty -= traded;
        lvl.total -= traded;
        remaining -= traded;
        if (ro.qty.value == 0) {
          index_.erase(ro.id.value);
          lvl.orders.pop_front();
        }
      }
      if (lvl.orders.empty()) bids_.erase(lvlit);
    }
  }
  return remaining;
}

bool RestingBook::verify() const {
  std::size_t counted = 0;
  const auto check_side = [&counted](const std::map<std::int64_t, Level>& book) -> bool {
    for (const auto& [price_key, lvl] : book) {
      if (lvl.orders.empty()) return false;
      std::int64_t sum = 0;
      for (const auto& o : lvl.orders) {
        if (o.qty.value <= 0) return false;
        if (o.price.paise != price_key) return false;
        sum += o.qty.value;
        ++counted;
      }
      if (sum != lvl.total.value) return false;
    }
    return true;
  };

  if (!check_side(bids_)) return false;
  if (!check_side(asks_)) return false;
  if (counted != index_.size()) return false;

  const auto bb = best_bid();
  const auto ba = best_ask();
  if (bb && ba && bb->paise >= ba->paise) return false;  // must be uncrossed
  return true;
}

}  // namespace brindco::sim
