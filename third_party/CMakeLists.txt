# Vendored, header-only third-party dependencies.
# Kept free of our warning flags (brindco_flags) on purpose.

add_library(expected INTERFACE)
target_include_directories(expected INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/expected)
add_library(brindco::expected ALIAS expected)
