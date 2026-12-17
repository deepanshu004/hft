cmake_minimum_required(VERSION 3.20)
project(brindco LANGUAGES CXX)

# ---- Language ----------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Export compile_commands.json for tooling (clangd, etc.)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---- Shared compile flags (warnings + optional sanitizers) -------------------
# Applied only to our own compiled targets, never to third_party.
# NOTE: -Wconversion / -Wsign-conversion are staged in deliberately in a later
# step (they are valuable for a trading engine but noisy to switch on all at
# once); the baseline turns on the high-signal set first.
add_library(brindco_flags INTERFACE)
target_compile_options(brindco_flags INTERFACE
  -Wall -Wextra -Wpedantic -Wshadow -Werror)

option(BRINDCO_SANITIZE "Enable AddressSanitizer + UBSan" OFF)
if(BRINDCO_SANITIZE)
  target_compile_options(brindco_flags INTERFACE
    -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(brindco_flags INTERFACE
    -fsanitize=address,undefined)
endif()

enable_testing()

find_package(Threads REQUIRED)

# ---- Workspace members -------------------------------------------------------
add_subdirectory(third_party)
add_subdirectory(shared)
add_subdirectory(telemetry)
add_subdirectory(journal)
add_subdirectory(pipeline)
add_subdirectory(net)
add_subdirectory(exchange_simulator)
add_subdirectory(trading_system)
add_subdirectory(deterministic_sim)
add_subdirectory(benchmarks)
add_subdirectory(tests)
