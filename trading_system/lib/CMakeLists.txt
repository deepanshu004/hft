add_library(trading_system STATIC
  src/order_book.cpp
  src/market_data_handler.cpp
  src/strategy_engine.cpp
  src/portfolio_manager.cpp
  src/order_manager.cpp
  src/risk_manager.cpp
  src/order_gateway.cpp
  src/recovery_manager.cpp
  src/reconciliation.cpp
  src/async_output_pipeline.cpp
  src/mmap_output_pipeline.cpp
  src/trading_engine.cpp)
target_include_directories(trading_system PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(trading_system
  PUBLIC
    brindco::shared_types
    brindco::shared_protocol
    brindco::shared_codec
    brindco::shared_instruments
    brindco::shared_config
    brindco::shared_time
    brindco::journal
    brindco::telemetry
    brindco::pipeline
  PRIVATE
    Threads::Threads
    brindco_flags)
add_library(brindco::trading_system ALIAS trading_system)
