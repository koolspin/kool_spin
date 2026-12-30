# Acceptance tests for specs/deck-views/spec.md: the crossfader's sides, CUE and
# PLAY, the sliders and the keys, the overview, and the window, with a session
# that the test makes up. The sides, the real session, and the renderer need
# kool_spin or an X server, so they can't run in a build loop's sandbox.

ks_add_test(ks_deck_views_model_acceptance_tests
    SOURCES controls_test.cpp overview_test.cpp transport_test.cpp
    LIBRARIES ks::analysis_results ks::client ks::engine ks::ipc ks::ui_model)
target_include_directories(ks_deck_views_model_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/../waveforms)

ks_add_test(ks_deck_views_sides_acceptance_tests
    SOURCES sides_test.cpp
    LIBRARIES ks::client ks::decode ks::dsp ks::engine ks::ipc ks::supervisor)
set(targets ks_deck_views_sides_acceptance_tests)

if(KS_BUILD_UI)
    # The window, with a session that the test makes up.
    ks_add_test(ks_deck_views_panels_acceptance_tests
        SOURCES panels_test.cpp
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
    # The window in a real session.
    ks_add_test(ks_deck_views_session_acceptance_tests
        SOURCES session_test.cpp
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
    # The renderer, on a display that nobody sees.
    ks_add_test(ks_deck_views_rows_acceptance_tests
        SOURCES rows_test.cpp
        LIBRARIES
            ks::analysis_results
            ks::client
            ks::ipc
            ks::supervisor
            ks::ui
            ks::ui_model
            Qt6::GuiPrivate)
    list(APPEND targets
        ks_deck_views_panels_acceptance_tests
        ks_deck_views_rows_acceptance_tests
        ks_deck_views_session_acceptance_tests)
endif()

foreach(target IN LISTS targets)
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/../waveforms
        ${CMAKE_CURRENT_SOURCE_DIR}/../ui-process
        ${CMAKE_CURRENT_SOURCE_DIR}/../session-journal
        ${CMAKE_CURRENT_SOURCE_DIR}/../state-folder
        ${CMAKE_CURRENT_SOURCE_DIR}/../supervisor-crash
        ${CMAKE_CURRENT_SOURCE_DIR}/../engine-restart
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
