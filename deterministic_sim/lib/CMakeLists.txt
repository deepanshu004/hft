add_library(deterministic_sim STATIC src/harness.cpp)
target_include_directories(deterministic_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(deterministic_sim
  PUBLIC
    brindco::exchange_simulator
    brindco::trading_system
    brindco::shared_time
    brindco::journal
  PRIVATE
    brindco_flags)
add_library(brindco::deterministic_sim ALIAS deterministic_sim)
