# net/ — minimal POSIX socket wrappers for Driver 2 (UDP feed, TCP sessions).
add_library(net STATIC src/net.cpp)
target_include_directories(net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(net PRIVATE brindco_flags)
add_library(brindco::net ALIAS net)
