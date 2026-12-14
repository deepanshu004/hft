# trading_system/ — APP 2, "the EMSX": the engine core (lib) + the networked app (Phase 4).
# The lib is the single source of engine behaviour; deterministic_sim (Driver 1) and the
# networked app both link it, so Driver 1 is authoritative for Driver 2.
add_subdirectory(lib)
add_subdirectory(app)
add_subdirectory(tests)
