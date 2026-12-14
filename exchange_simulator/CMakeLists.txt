# exchange_simulator/ — APP 1, "the Exchange": matching engine, resting book, the seeded
# market-data stream generator, and fault injection. Built as a library (+ tests) now; the
# networked servers (UDP publisher, TCP gateways) wrap this lib in Phase 4.
add_subdirectory(lib)
add_subdirectory(app)
add_subdirectory(tests)
