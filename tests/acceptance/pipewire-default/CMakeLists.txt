# Acceptance tests for specs/pipewire-default/spec.md: what the default
# backend is, and the audio thread's real-time priority. On Linux, they play
# through the pipewire-backend tests' private PipeWire, never the machine's
# own audio. Those that need real-time priority skip themselves where the
# hard RLIMIT_RTPRIO is below 95, unless KS_REQUIRE_REALTIME=1, as in CI,
# makes that a failure.

ks_add_test(ks_pipewire_default_acceptance_tests
    SOURCES health_test.cpp
    LIBRARIES ks::engine ks::engine_app ks::ipc)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(backend_tests ${CMAKE_CURRENT_SOURCE_DIR}/../pipewire-backend)
    target_sources(ks_pipewire_default_acceptance_tests PRIVATE
        ${backend_tests}/pipewire_support.cpp
        programs_test.cpp
        realtime_test.cpp
        system_backend_test.cpp)
    target_link_libraries(ks_pipewire_default_acceptance_tests PRIVATE ks::supervisor)
    target_include_directories(ks_pipewire_default_acceptance_tests PRIVATE
        ${backend_tests}
        ${CMAKE_CURRENT_SOURCE_DIR}/../processes
        ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol
        ${CMAKE_CURRENT_SOURCE_DIR}/../segments)
    target_compile_definitions(ks_pipewire_default_acceptance_tests PRIVATE
        KS_PIPEWIRE_TEST_CONFIG="${backend_tests}/config"
        KS_HARNESS_PATH="$<TARGET_FILE:ks-harness>"
        KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
        KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
        KS_PLAY_PATH="$<TARGET_FILE:ks-play>"
        KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>")
    add_dependencies(ks_pipewire_default_acceptance_tests
        kool_spin ks-engine ks-harness ks-play ks_process_probe)

    # A libpipewire that's too old, under the real one's soname: once a
    # process has loaded it, dlopen() gives it in place of the real one. The
    # backend loads the library once in a process, so its test has a program
    # of its own.
    add_library(ks_fake_system_pipewire MODULE ${backend_tests}/fake_pipewire.cpp)
    target_compile_definitions(ks_fake_system_pipewire PRIVATE KS_FAKE_VERSION="0.3.85")
    target_link_libraries(ks_fake_system_pipewire PRIVATE ks::warnings)
    target_link_options(ks_fake_system_pipewire PRIVATE -Wl,-soname,libpipewire-0.3.so.0)
    ks_add_test(ks_pipewire_unusable_acceptance_tests
        SOURCES unusable_library_test.cpp
        LIBRARIES ks::engine ${CMAKE_DL_LIBS})
    target_compile_definitions(ks_pipewire_unusable_acceptance_tests PRIVATE
        KS_FAKE_PIPEWIRE="$<TARGET_FILE:ks_fake_system_pipewire>")
    add_dependencies(ks_pipewire_unusable_acceptance_tests ks_fake_system_pipewire)
else()
    target_sources(ks_pipewire_default_acceptance_tests PRIVATE elsewhere_test.cpp)
endif()
