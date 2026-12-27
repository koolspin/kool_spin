# Acceptance tests for specs/ui-process/spec.md: the UI's messages, kool_spin
# starting and watching its UI, what ks::client and ks::ui_model add, and the
# real window. Each test that runs the programs uses runtime and log folders
# of its own, so they can run in parallel. No test opens a window on a real
# display: those that start Qt ask for the offscreen platform.

ks_add_test(ks_ui_model_acceptance_tests
    SOURCES messages_test.cpp model_test.cpp
    LIBRARIES ks::ipc ks::client ks::ui_model)

# Stands in for ks-ui, without Qt.
add_executable(ks_ui_probe ui_probe.cpp)
target_link_libraries(ks_ui_probe PRIVATE ks::ipc ks::warnings)

ks_add_test(ks_ui_supervisor_acceptance_tests
    SOURCES client_test.cpp supervisor_ui_test.cpp
    LIBRARIES ks::client ks::decode ks::dsp ks::engine ks::ipc ks::supervisor)
set(targets ks_ui_supervisor_acceptance_tests)

# The real window, and the real ks-ui.
if(KS_BUILD_UI)
    ks_add_test(ks_ui_window_acceptance_tests
        SOURCES chaos_ui_test.cpp window_ui_test.cpp
        LIBRARIES ks::client ks::decode ks::dsp ks::engine ks::ipc ks::supervisor ks::ui)
    add_dependencies(ks_ui_window_acceptance_tests ks-ui)
    list(APPEND targets ks_ui_window_acceptance_tests)
endif()

foreach(target IN LISTS targets)
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../supervisor-crash
        ${CMAKE_CURRENT_SOURCE_DIR}/../engine-restart
        ${CMAKE_CURRENT_SOURCE_DIR}/../ks-play
        ${CMAKE_CURRENT_SOURCE_DIR}/../track-loading
        ${CMAKE_CURRENT_SOURCE_DIR}/../logs
        ${CMAKE_CURRENT_SOURCE_DIR}/../client-rings
        ${CMAKE_CURRENT_SOURCE_DIR}/../processes
        ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol
        ${CMAKE_CURRENT_SOURCE_DIR}/../segments
        ${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker)

    # The programs the tests run, and the decode-worker tests' fixtures.
    target_compile_definitions(${target} PRIVATE
        KS_UI_PROBE_PATH="$<TARGET_FILE:ks_ui_probe>"
        KS_LOCK_HOLDER_PATH="$<TARGET_FILE:ks_lock_holder>"
        KS_ON_TERMINAL_PATH="$<TARGET_FILE:ks_on_terminal>"
        KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
        KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
        KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>"
        KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
        KS_FAKE_WORKER_PATH="$<TARGET_FILE:ks_fake_worker>"
        KS_PLAY_PATH="$<TARGET_FILE:ks-play>"
        KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
    add_dependencies(${target}
        kool_spin ks-engine ks-worker ks-play ks_process_probe ks_fake_worker
        ks_lock_holder ks_on_terminal ks_ui_probe)
endforeach()
