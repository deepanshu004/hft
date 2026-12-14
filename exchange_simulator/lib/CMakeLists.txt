add_library(exchange_simulator STATIC
  src/resting_book.cpp
  src/stream_generator.cpp
  src/matching_engine.cpp)
target_include_directories(exchange_simulator PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(exchange_simulator
  PUBLIC
    brindco::shared_types
    brindco::shared_instruments
    brindco::shared_protocol
  PRIVATE
    brindco_flags)
add_library(brindco::exchange_simulator ALIAS exchange_simulator)
