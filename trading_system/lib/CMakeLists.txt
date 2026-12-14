add_library(trading_system STATIC
  src/order_book.cpp
  src/market_data_handler.cpp
  src/strategy_engine.cpp
  src/portfolio_manager.cpp)
target_include_directories(trading_system PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trading_system
  PUBLIC
    brindco::shared_types
    brindco::shared_protocol
    brindco::shared_codec
    brindco::shared_instruments
  PRIVATE
    brindco_flags)
add_library(brindco::trading_system ALIAS trading_system)
