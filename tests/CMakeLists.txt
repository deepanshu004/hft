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

# L3 memory-mapped journal: mmap append + async msync thread (needs Threads).
add_executable(mmap_journal_test mmap_journal_test.cpp)
target_link_libraries(mmap_journal_test PRIVATE
  brindco::journal
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME mmap_journal_test COMMAND mmap_journal_test)

# L2 async-output primitives (lock-free rings + sequence). Threaded, so it needs Threads.
add_executable(ring_test ${CMAKE_CURRENT_SOURCE_DIR}/../pipeline/tests/ring_test.cpp)
target_link_libraries(ring_test PRIVATE
  brindco::pipeline
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME ring_test COMMAND ring_test)

# L2 async-output pipeline: journal thread + sender thread, durable-before-send watermark.
add_executable(pipeline_test pipeline_test.cpp)
target_link_libraries(pipeline_test PRIVATE
  brindco::trading_system
  brindco::journal
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME pipeline_test COMMAND pipeline_test)

# The engine driven end to end in L2 mode: publish/send/journal + risk reservations + replay.
add_executable(engine_l2_test engine_l2_test.cpp)
target_link_libraries(engine_l2_test PRIVATE
  brindco::trading_system
  brindco::journal
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME engine_l2_test COMMAND engine_l2_test)

# The engine driven end to end in L3 mode: mmap journal + send-immediately, mmap replay, and
# order-level exchange reconciliation (the L3 power-loss backstop).
add_executable(engine_l3_test engine_l3_test.cpp)
target_link_libraries(engine_l3_test PRIVATE
  brindco::trading_system
  brindco::journal
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME engine_l3_test COMMAND engine_l3_test)

# L3 inline mode: send on the engine thread (no sender thread / ring), write-ahead preserved.
add_executable(mmap_inline_test mmap_inline_test.cpp)
target_link_libraries(mmap_inline_test PRIVATE
  brindco::trading_system
  brindco::journal
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME mmap_inline_test COMMAND mmap_inline_test)

# The lock-free SPSC inbound report path, exercised cross-thread (producer thread -> engine).
add_executable(report_ingress_test report_ingress_test.cpp)
target_link_libraries(report_ingress_test PRIVATE
  brindco::trading_system
  brindco::journal
  brindco::shared_testing
  Threads::Threads
  brindco_flags)
add_test(NAME report_ingress_test COMMAND report_ingress_test)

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
