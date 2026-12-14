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
