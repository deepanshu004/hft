# telemetry/ — latency histograms and stage timing. Header-only for now.
add_library(telemetry INTERFACE)
target_include_directories(telemetry INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(telemetry INTERFACE brindco::shared_types)
add_library(brindco::telemetry ALIAS telemetry)
