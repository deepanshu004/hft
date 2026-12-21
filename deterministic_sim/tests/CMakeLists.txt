function(driver_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE
    brindco::deterministic_sim
    brindco::shared_testing
    brindco_flags)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

driver_test(full_run_test)
driver_test(exactly_once_crash_test)
driver_test(exec_report_faults_test)
driver_test(kill_switch_timing_test)
driver_test(reconciliation_break_test)
driver_test(gap_recovery_test)
driver_test(kill_on_runaway_test)
