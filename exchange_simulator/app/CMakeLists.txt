add_executable(exchange_server exchange_server.cpp)
target_link_libraries(exchange_server PRIVATE
  brindco::exchange_simulator
  brindco::net
  brindco::shared_protocol
  Threads::Threads
  brindco_flags)
