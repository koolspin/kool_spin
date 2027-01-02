# Acceptance tests for specs/level-meter/spec.md: what the engine measures and
# publishes, the meter's scale and light, the meter in the window, with a session
# that the test makes up, and in a real session, which needs kool_spin.

ks_add_test(ks_level_meter_acceptance_tests
    SOURCES
        meter_model_test.cpp
        meter_test.cpp
    LIBRARIES ks::client ks::engine ks::ipc ks::ui_model)

# With the helpers of the ks-play tests, and everything they build on.
ks_add_test(ks_level_meter_session_acceptance_tests
    SOURCES meter_session_test.cpp
    LIBRARIES ks::client ks::decode ks::dsp ks::ipc ks::supervisor)
set(targets ks_level_meter_session_acceptance_tests)

if(KS_BUILD_UI)
    ks_add_test(ks_level_meter_window_acceptance_tests
        SOURCES meter_window_test.cpp
        LIBRARIES
            ks::analysis_results
            ks::client
            ks::decode
            ks::dsp
            ks::engine
            ks::ipc
            ks::supervisor
            ks::ui
            ks::ui_model
            Qt6::GuiPrivate)
    list(APPEND targets ks_level_meter_window_acceptance_tests)
endif()

foreach(target IN LISTS targets)
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../deck-views
        ${CMAKE_CURRENT_SOURCE_DIR}/../waveforms
        ${CMAKE_CURRENT_SOURCE_DIR}/../ui-process
        ${CMAKE_CURRENT_SOURCE_DIR}/../session-journal
        ${CMAKE_CURRENT_SOURCE_DIR}/../state-folder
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

    # The programs the tests run, and those that the helpers' headers name.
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
