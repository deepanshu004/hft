#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <vector>

#include <exchange_simulator/resting_book.hpp>
#include <exchange_simulator/sim_config.hpp>
#include <shared/protocol/messages.hpp>
#include <shared/types/ids.hpp>
#include <shared/types/price.hpp>
#include <shared/types/quantity.hpp>
#include <shared/types/side.hpp>

namespace brindco::sim {

// A ground-truth arbitrage opportunity, logged by the simulator at the instant it appears.
struct Opportunity {
  std::int64_t ts_ns{};
  int direction{};  // +1: future rich (sell future / buy stock);  -1: future cheap
  Price stock_bid{};
  Price stock_ask{};
  Price future_bid{};
  Price future_ask{};
  std::int64_t edge_paise{};  // executable edge beyond fair value
};

// Observed properties of a generated stream (for tests and reporting).
struct Stats {
  std::size_t total = 0;
  std::size_t adds = 0;
  std::size_t cancels = 0;
  std::size_t modifies = 0;
  std::size_t trades = 0;
  std::size_t max_stock_depth_bid = 0;  // high-water during the burst
  std::size_t max_stock_depth_ask = 0;
  std::int64_t first_ts = 0;
  std::int64_t last_ts = 0;
  std::int64_t burst_boundary_ts = 0;  // ts of the first steady-state message
};

// Deterministic, seeded generator of the standard market-data stream. The stock carries the
// deep order book and the mix-driven churn; the future is quoted top-of-book and periodically
// dislocated beyond the arbitrage threshold to create (and then close) opportunities.
class StreamGenerator {
 public:
  using Sink = std::function<void(const proto::MdMessage&)>;

  explicit StreamGenerator(StreamSpec spec);

  // Generate the full stream in order, invoking `sink` once per message.
  void generate(const Sink& sink);

  const std::vector<Opportunity>& opportunities() const { return opportunities_; }
  const Stats& stats() const { return stats_; }
  bool books_valid() const { return stock_book_.verify() && future_book_.verify(); }

  // Final book state after generate() — used to cross-check engine reconstruction.
  const RestingBook& stock_book() const { return stock_book_; }
  const RestingBook& future_book() const { return future_book_; }

 private:
  // A pending future-book operation, emitted over subsequent iterations.
  struct FutureOp {
    proto::MdType type{};
    Side side{};
    OrderId id{};   // for Cancel: the existing id; for Add: minted at emit time
    Price price{};
    Qty qty{};
    bool log_opportunity = false;
  };

  struct LiveSet {
    std::vector<OrderId> ids;
    std::vector<std::size_t> pos_by_id;  // sparse: index = id.value, value = slot (or npos)
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    void ensure(std::uint64_t id_value) {
      if (id_value >= pos_by_id.size()) pos_by_id.resize(id_value + 1, npos);
    }
    void add(OrderId id) {
      ensure(id.value);
      pos_by_id[id.value] = ids.size();
      ids.push_back(id);
    }
    void remove(OrderId id) {
      if (id.value >= pos_by_id.size()) return;
      const std::size_t slot = pos_by_id[id.value];
      if (slot == npos) return;
      const OrderId moved = ids.back();
      ids[slot] = moved;
      pos_by_id[moved.value] = slot;
      ids.pop_back();
      pos_by_id[id.value] = npos;
    }
    bool empty() const { return ids.empty(); }
    std::size_t size() const { return ids.size(); }
    OrderId pick(std::uint64_t r) const { return ids[r % ids.size()]; }
  };

  // Random helpers (std::mt19937_64 with manual range mapping for reproducibility).
  std::uint64_t rand_u64() { return rng_(); }
  std::size_t rand_below(std::size_t n) { return static_cast<std::size_t>(rng_() % n); }

  void emit_stock_message(const Sink& sink, bool burst, std::int64_t ts);
  void emit_future_op(const Sink& sink, FutureOp op, std::int64_t ts);
  void schedule_future_update(bool dislocate, int direction);
  void maybe_log_opportunity(std::int64_t ts);

  StreamSpec spec_;
  std::mt19937_64 rng_; // 64-bit Mersenne Twister pseudo-random number generator

  RestingBook stock_book_;
  RestingBook future_book_;
  LiveSet stock_live_;

  std::vector<FutureOp> pending_;  // drained front-to-back (small)
  std::size_t pending_head_ = 0;

  std::optional<OrderId> future_bid_id_;
  std::optional<OrderId> future_ask_id_;
  Price future_bid_px_{};
  Price future_ask_px_{};
  Qty future_qty_{50};

  std::uint64_t next_oid_ = 1;
  std::uint64_t next_seq_ = 1;

  std::vector<Opportunity> opportunities_;
  Stats stats_;
};

}  // namespace brindco::sim
