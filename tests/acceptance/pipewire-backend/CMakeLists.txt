# Acceptance tests for specs/pipewire-backend/spec.md: Catch2 tests of
# ks::engine's PipeWire backend. On Linux, those that play do so through a
# private PipeWire daemon with null sinks (pipewire_support.h), never the
# machine's own. They skip themselves where pipewire or WirePlumber 0.4 isn't
# installed, unless KS_REQUIRE_PIPEWIRE=1, as in CI, makes that a failure.

ks_add_test(ks_pipewire_backend_acceptance_tests
    SOURCES
        format_test.cpp
        no_daemon_test.cpp
    LIBRARIES ks::engine)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(ks_pipewire_backend_acceptance_tests PRIVATE
        devices_test.cpp
        library_test.cpp
        loss_test.cpp
        pipewire_support.cpp
        playing_test.cpp
        programs_test.cpp)
    target_link_libraries(ks_pipewire_backend_acceptance_tests PRIVATE ks::ipc ks::supervisor)

    # Loading the library is internal to ks::engine (requirement 2). The
    # other helpers are the processes tests', and what they build on.
    target_include_directories(ks_pipewire_backend_acceptance_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/engine
        ${CMAKE_CURRENT_SOURCE_DIR}/../processes
        ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol
        ${CMAKE_CURRENT_SOURCE_DIR}/../segments)

    # Stand-ins for libpipewire: one that's too old, and one that says it's
    # 1.0.5 and has nothing else.
    add_library(ks_fake_pipewire_old MODULE fake_pipewire.cpp)
    target_compile_definitions(ks_fake_pipewire_old PRIVATE KS_FAKE_VERSION="0.3.85")
    add_library(ks_fake_pipewire_incomplete MODULE fake_pipewire.cpp)
    target_compile_definitions(ks_fake_pipewire_incomplete PRIVATE KS_FAKE_VERSION="1.0.5")
    target_link_libraries(ks_fake_pipewire_old PRIVATE ks::warnings)
    target_link_libraries(ks_fake_pipewire_incomplete PRIVATE ks::warnings)

    target_compile_definitions(ks_pipewire_backend_acceptance_tests PRIVATE
        KS_PIPEWIRE_TEST_CONFIG="${CMAKE_CURRENT_SOURCE_DIR}/config"
        KS_FAKE_PIPEWIRE_OLD="$<TARGET_FILE:ks_fake_pipewire_old>"
        KS_FAKE_PIPEWIRE_INCOMPLETE="$<TARGET_FILE:ks_fake_pipewire_incomplete>"
        KS_HARNESS_PATH="$<TARGET_FILE:ks-harness>"
        KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
        KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
        KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>")
    add_dependencies(ks_pipewire_backend_acceptance_tests
        kool_spin ks-engine ks-harness ks_process_probe
        ks_fake_pipewire_old ks_fake_pipewire_incomplete)
endif()
