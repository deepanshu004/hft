# deterministic_sim/ — DRIVER 1: the authoritative, in-process, single-thread composition
# root. It is allowed to depend on both exchange_simulator and trading_system (it composes
# them); that is not an app->app dependency.
add_subdirectory(lib)
add_subdirectory(app)
add_subdirectory(tests)
