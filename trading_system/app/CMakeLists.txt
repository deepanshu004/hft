add_executable(emsx_client emsx_client.cpp)
target_link_libraries(emsx_client PRIVATE
  brindco::trading_system
  brindco::net
  brindco::shared_protocol
  Threads::Threads
  brindco_flags)
