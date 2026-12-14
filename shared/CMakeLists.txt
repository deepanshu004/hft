# shared/ — the CONTRACT layer. The ONLY thing all three apps may depend on.
# Rule: apps -> shared (yes); app -> app (never). No business logic lives here.
# All header-only (INTERFACE) at this stage.

add_library(shared_types INTERFACE)
target_include_directories(shared_types INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/types/include)
target_link_libraries(shared_types INTERFACE brindco::expected)
add_library(brindco::shared_types ALIAS shared_types)

add_library(shared_time INTERFACE)
target_include_directories(shared_time INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/time/include)
target_link_libraries(shared_time INTERFACE brindco::shared_types)
add_library(brindco::shared_time ALIAS shared_time)

add_library(shared_instruments INTERFACE)
target_include_directories(shared_instruments INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/instruments/include)
target_link_libraries(shared_instruments INTERFACE brindco::shared_types)
add_library(brindco::shared_instruments ALIAS shared_instruments)

add_library(shared_protocol INTERFACE)
target_include_directories(shared_protocol INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/protocol/include)
target_link_libraries(shared_protocol INTERFACE brindco::shared_types)
add_library(brindco::shared_protocol ALIAS shared_protocol)

add_library(shared_codec INTERFACE)
target_include_directories(shared_codec INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/codec/include)
target_link_libraries(shared_codec INTERFACE brindco::shared_protocol)
add_library(brindco::shared_codec ALIAS shared_codec)

add_library(shared_testing INTERFACE)
target_include_directories(shared_testing INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/testing/include)
add_library(brindco::shared_testing ALIAS shared_testing)

add_library(shared_config INTERFACE)
target_include_directories(shared_config INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/config/include)
add_library(brindco::shared_config ALIAS shared_config)
