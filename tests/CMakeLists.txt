# Cross-cutting tests. Each test is a standalone executable registered with CTest.
# (Unit tests specific to a module live alongside that module; this directory is for the
#  shared foundation now, and cross-app scenarios later.)

function(brindco_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE
    brindco::shared_types
    brindco::shared_time
    brindco::shared_instruments
    brindco::shared_protocol
    brindco::shared_codec
    brindco::shared_testing
    brindco::telemetry
    brindco::journal
    brindco_flags)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

brindco_test(smoke_test)
brindco_test(histogram_test)
brindco_test(journal_test)
brindco_test(wire_test)

# Cross-app scenario tests link more than one app library (apps never link each other;
# tests may). Reconstruction: the engine, fed the generated stream, rebuilds the book.
add_executable(reconstruction_test reconstruction_test.cpp)
target_link_libraries(reconstruction_test PRIVATE
  brindco::exchange_simulator
  brindco::trading_system
  brindco::shared_codec
  brindco::shared_testing
  brindco_flags)
add_test(NAME reconstruction_test COMMAND reconstruction_test)

# End-to-end pipeline: engine driven by market data against the in-process exchange.
add_executable(engine_pipeline_test engine_pipeline_test.cpp)
target_link_libraries(engine_pipeline_test PRIVATE
  brindco::exchange_simulator
  brindco::trading_system
  brindco::shared_testing
  brindco_flags)
add_test(NAME engine_pipeline_test COMMAND engine_pipeline_test)

# Socket-layer loopback smoke test (needs threads).
add_executable(net_test net_test.cpp)
target_link_libraries(net_test PRIVATE
  brindco::net
  brindco::shared_protocol
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME net_test COMMAND net_test)
