// Cross-app: the engine, fed the generator's stream through the market-data handler and
// order book, reconstructs exactly the same book the exchange simulator holds.
#include <array>
#include <cstddef>
#include <span>

#include <exchange_simulator/stream_generator.hpp>
#include <shared/codec/codec.hpp>
#include <shared/testing/check.hpp>
#include <trading_system/market_data_handler.hpp>
#include <trading_system/order_book.hpp>

using namespace brindco;

int main() {
  sim::StreamSpec spec;
  // A shorter stream keeps this integration test quick while exercising all message types.
  spec.total_messages = 200'000;
  spec.burst_messages = 100'000;

  sim::StreamGenerator gen(spec);

  OrderBook stock;
  OrderBook future;
  MarketDataHandler mdh;
  std::size_t gaps = 0;
  std::size_t dups = 0;
  std::array<std::byte, 128> buf{};

  gen.generate([&](const proto::MdMessage& m) {
    const std::size_t n = codec::encode(m, buf);
    const auto d = mdh.on_bytes(std::span<const std::byte>(buf.data(), n));
    if (d.status == MarketDataHandler::Status::Gap) ++gaps;
    if (d.status == MarketDataHandler::Status::Duplicate) ++dups;
    if (d.msg.instrument == spec.stock) {
      stock.apply(d.msg);
    } else {
      future.apply(d.msg);
    }
  });

  // A clean stream has no gaps and no duplicates.
  CHECK(gaps == 0);
  CHECK(dups == 0);

  // The engine's reconstruction matches the simulator's own books exactly.
  CHECK(stock.live_orders() == gen.stock_book().live_orders());
  CHECK(future.live_orders() == gen.future_book().live_orders());
  CHECK(stock.best_bid() == gen.stock_book().best_bid());
  CHECK(stock.best_ask() == gen.stock_book().best_ask());
  CHECK(future.best_bid() == gen.future_book().best_bid());
  CHECK(future.best_ask() == gen.future_book().best_ask());
  CHECK(stock.verify());
  CHECK(future.verify());

  RETURN_TEST_RESULT();
}
