# journal/ — the append-only event store (source of truth). Compiled static library.
add_library(journal STATIC
  src/file_journal.cpp
  src/async_journal.cpp
  src/mmap_journal.cpp)
target_include_directories(journal PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(journal
  PUBLIC brindco::shared_types Threads::Threads
  PRIVATE brindco_flags)
add_library(brindco::journal ALIAS journal)
