# Acceptance tests for specs/waveforms/spec.md: where the playhead is, what a row
# shows, the renderer, and the waveforms in the real window. The tests that draw
# use a display that nobody sees (xvfb_support.h), and never the developer's,
# except the [hardware] one, which draws into an image with the machine's own
# graphics driver.

ks_add_test(ks_waveform_model_acceptance_tests
    SOURCES geometry_test.cpp playhead_test.cpp
    LIBRARIES ks::analysis_results ks::client ks::ipc ks::ui_model)

if(NOT KS_BUILD_UI)
    return()
endif()

ks_add_test(ks_waveform_renderer_acceptance_tests
    SOURCES renderer_test.cpp
    LIBRARIES
        ks::analysis_results
        ks::client
        ks::ipc
        ks::supervisor
        ks::ui
        ks::ui_model
        Qt6::GuiPrivate)

ks_add_test(ks_waveform_window_acceptance_tests
    SOURCES window_waveform_test.cpp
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

foreach(target ks_waveform_renderer_acceptance_tests ks_waveform_window_acceptance_tests)
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../ui-process
        ${CMAKE_CURRENT_SOURCE_DIR}/../supervisor-crash
        ${CMAKE_CURRENT_SOURCE_DIR}/../engine-restart
        ${CMAKE_CURRENT_SOURCE_DIR}/../analysis-job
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
        KS_FAKE_ANALYSIS_WORKER_PATH="$<TARGET_FILE:ks_fake_analysis_worker>"
        KS_PLAY_PATH="$<TARGET_FILE:ks-play>"
        KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
    add_dependencies(${target}
        kool_spin ks-engine ks-worker ks-play ks_process_probe ks_fake_worker
        ks_fake_analysis_worker ks_lock_holder ks_on_terminal ks_ui_probe)
endforeach()
