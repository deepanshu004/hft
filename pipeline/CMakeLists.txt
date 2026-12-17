# pipeline/ — lock-free concurrency primitives for the L2 async output path (LMAX
# Disruptor-style): a cache-line-padded Sequence cursor, a preallocated SPSC ring, and a
# preallocated multicast ring. Header-only; the pipeline that ties them to the journal and the
# exchange link lives in trading_system (it knows the engine's event and order types).
add_library(pipeline INTERFACE)
target_include_directories(pipeline INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(pipeline INTERFACE Threads::Threads)
add_library(brindco::pipeline ALIAS pipeline)
