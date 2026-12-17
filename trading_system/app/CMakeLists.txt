add_executable(emsx_client emsx_client.cpp)
target_link_libraries(emsx_client PRIVATE
  brindco::trading_system
  brindco::net
  brindco::shared_protocol
  Threads::Threads
  brindco_flags)

# Read-only decoder for the binary event journal (debugging / auditing / replay inspection).
add_executable(journal_reader journal_reader.cpp)
target_link_libraries(journal_reader PRIVATE
  brindco::trading_system
  brindco::journal
  brindco_flags)
