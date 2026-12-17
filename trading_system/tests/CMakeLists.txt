function(trading_system_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE
    brindco::trading_system
    brindco::shared_testing
    brindco_flags)
  add_test(NAME ${name} COMMAND ${name})
endfunction()

trading_system_test(order_book_test)
trading_system_test(market_data_handler_test)
trading_system_test(strategy_engine_test)
trading_system_test(portfolio_manager_test)
trading_system_test(order_manager_test)
trading_system_test(risk_manager_test)
trading_system_test(kill_switch_test)
trading_system_test(order_gateway_test)
trading_system_test(reconciliation_test)
trading_system_test(order_reconciliation_test)
