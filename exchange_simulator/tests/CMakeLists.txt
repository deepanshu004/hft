function(exchange_sim_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE
    brindco::exchange_simulator
    brindco::shared_testing
    brindco_flags)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

exchange_sim_test(resting_book_test)
exchange_sim_test(stream_generator_test)
exchange_sim_test(fault_injector_test)
exchange_sim_test(matching_engine_test)
