#include <trading_system/order_book.hpp>

#include <iterator>

namespace brindco {

void OrderBook::apply(const proto::MdMessage& m) {
  // std::fprintf(stderr, "Order Book Function Started");
  
  switch (m.type) {
    case proto::MdType::Add:
      do_add(m.book_order, m.side, m.price, m.qty);
      break;
    case proto::MdType::Modify:
      do_set_qty(m.book_order, m.qty);
      break;
    case proto::MdType::Cancel:
      do_remove(m.book_order);
      break;
    case proto::MdType::Trade:
      do_reduce(m.book_order, m.qty);
      break;
  }
}

void OrderBook::do_add(OrderId id, Side side, Price price, Qty qty) {
  if (qty.value <= 0) return;
  if (index_.find(id.value) != index_.end()) return;  // tolerate a duplicate Add
  auto& book = book_for(side);
  Level& lvl = book[price.paise];
  lvl.orders.push_back(Entry{id, side, price, qty});
  lvl.total += qty;
  index_.emplace(id.value, Locator{side, price.paise, std::prev(lvl.orders.end())});
}

void OrderBook::do_remove(OrderId id) {
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return;
  const Locator loc = idx->second;
  auto& book = book_for(loc.side);
  const auto lvlit = book.find(loc.price_key);
  Level& lvl = lvlit->second;
  lvl.total -= loc.it->qty;
  lvl.orders.erase(loc.it);
  if (lvl.orders.empty()) book.erase(lvlit);
  index_.erase(idx);
}

void OrderBook::do_set_qty(OrderId id, Qty qty) {
  if (qty.value <= 0) {
    do_remove(id);
    return;
  }
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return;
  const Locator& loc = idx->second;
  Level& lvl = book_for(loc.side).find(loc.price_key)->second;
  lvl.total += Qty{qty.value - loc.it->qty.value};
  loc.it->qty = qty;
}

void OrderBook::do_reduce(OrderId id, Qty by) {
  const auto idx = index_.find(id.value);
  if (idx == index_.end()) return;
  const std::int64_t remaining = idx->second.it->qty.value - by.value;
  if (remaining <= 0) {
    do_remove(id);
    return;
  }
  const Locator& loc = idx->second;
  Level& lvl = book_for(loc.side).find(loc.price_key)->second;
  lvl.total += Qty{-by.value};
  loc.it->qty = Qty{remaining};
}

std::optional<Price> OrderBook::best_bid() const {
  if (bids_.empty()) return std::nullopt;
  return Price{bids_.rbegin()->first};
}

std::optional<Price> OrderBook::best_ask() const {
  if (asks_.empty()) return std::nullopt;
  return Price{asks_.begin()->first};
}

Qty OrderBook::qty_at(Side side, Price price) const {
  const auto& book = book_for(side);
  const auto it = book.find(price.paise);
  return it == book.end() ? Qty{0} : it->second.total;
}

std::size_t OrderBook::depth(Side side) const { return book_for(side).size(); }

bool OrderBook::verify() const {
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
  if (bb && ba && bb->paise >= ba->paise) return false;
  return true;
}

}  // namespace brindco
