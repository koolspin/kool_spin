find_package(Catch2 3 CONFIG REQUIRED)
include(Catch)

# ks_add_test(<name> SOURCES <file>... [LIBRARIES <target>...])
#
# Builds a Catch2 test executable and registers its test cases with CTest.
function(ks_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "SOURCES;LIBRARIES")
    add_executable(${name} ${arg_SOURCES})
    target_link_libraries(${name} PRIVATE ${arg_LIBRARIES} ks::warnings Catch2::Catch2WithMain)
    # Discover test cases when CTest runs, not at build time, so a sanitizer
    # report shows up as a failing test rather than a broken build. Each
    # test's tags become its CTest labels, so `ctest -L hardware` picks
    # the tests tagged [hardware].
    catch_discover_tests(${name} DISCOVERY_MODE PRE_TEST ADD_TAGS_AS_LABELS)
endfunction()

ks_add_test(ks_core_tests
    SOURCES core/realtime_test.cpp
    LIBRARIES ks::core)

# Smoke tests for the library and analysis dependencies (ADR 0004 §10): each
# builds, links, and works, on every platform and preset.
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(SQLiteCpp CONFIG REQUIRED)
find_package(taglib CONFIG REQUIRED)
find_package(xxHash CONFIG REQUIRED)
find_package(Ebur128 REQUIRED)
ks_add_test(ks_deps_tests
    SOURCES
        deps/ebur128_test.cpp
        deps/qm_dsp_test.cpp
        deps/sqlite_test.cpp
        deps/taglib_test.cpp
        deps/xxhash_test.cpp
    LIBRARIES
        Ebur128::ebur128
        ks::qm_dsp
        SQLiteCpp
        unofficial::sqlite3::sqlite3
        TagLib::tag
        xxHash::xxhash)

ks_add_test(ks_client_tests
    SOURCES
        client/command_test.cpp
        client/decode_queue_test.cpp
        client/event_queue_test.cpp
        client/read_queue_test.cpp
        client/session_test.cpp
        client/snapshot_test.cpp
    LIBRARIES ks::client)
# ks::client's private headers, such as decode_queue.h.
target_include_directories(ks_client_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/client)

ks_add_test(ks_play_app_tests
    SOURCES
        play_app/numbers_test.cpp
        play_app/options_test.cpp
        play_app/run_test.cpp
        play_app/status_format_test.cpp
    LIBRARIES ks::play_app)
# ks_play_app's private headers, such as numbers.h.
target_include_directories(ks_play_app_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/apps/play)

ks_add_test(ks_dsp_tests
    SOURCES dsp/sine_oscillator_test.cpp
            dsp/frequency_meter_test.cpp
    LIBRARIES ks::dsp)

ks_add_test(ks_engine_tests
    SOURCES
        engine/command_test.cpp
        engine/deck_test.cpp
        engine/device_loss_test.cpp
        engine/engine_test.cpp
        engine/mixer_test.cpp
        engine/pipewire_latency_test.cpp
        engine/render_core_test.cpp
        engine/resume_test.cpp
        engine/safety_test.cpp
    LIBRARIES ks::engine)
# ks::engine's private headers, such as pipewire_latency.h.
target_include_directories(ks_engine_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/engine)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(ks_engine_tests PRIVATE engine/pipewire_library_test.cpp)
endif()

ks_add_test(ks_harness_tests
    SOURCES
        harness/device_mode_test.cpp
        harness/encode_test.cpp
        harness/file_mode_test.cpp
        harness/options_test.cpp
        harness/player_test.cpp
        harness/report_test.cpp
        harness/run_test.cpp
        harness/script_lexer_test.cpp
        harness/script_test.cpp
        harness/signals_test.cpp
        harness/tracks_test.cpp
    LIBRARIES ks::harness)
# The harness's private headers, such as script_lexer.h.
target_include_directories(ks_harness_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/apps/harness)

ks_add_test(ks_ipc_tests
    SOURCES
        ipc/log_format_test.cpp
        ipc/log_test.cpp
        ipc/peer_test.cpp
        ipc/region_test.cpp
        ipc/seqlock_test.cpp
        ipc/spsc_ring_test.cpp
        ipc/state_dir_test.cpp
    LIBRARIES ks::ipc)

ks_add_test(ks_library_tests
    SOURCES
        library/analyses_test.cpp
        library/analysis_cache_test.cpp
        library/analyze_plan_test.cpp
        library/analyze_test.cpp
        library/backups_test.cpp
        library/database_test.cpp
        library/files_test.cpp
        library/folders_test.cpp
        library/match_test.cpp
        library/paths_test.cpp
        library/reading_test.cpp
        library/scan_test.cpp
        library/query_test.cpp
        library/search_index_test.cpp
        library/search_plans_test.cpp
        library/search_test.cpp
        library/walk_test.cpp
    LIBRARIES ks::library ks::ipc)
# backups_test.cpp, reading_test.cpp, scan_test.cpp, and walk_test.cpp test
# ks::library's private backups.h, reading.h, and walk.h.
target_include_directories(ks_library_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/library)

ks_add_test(ks_analysis_tests
    SOURCES
        analysis/analyzer_test.cpp
        analysis/grid_fit_test.cpp
        analysis/tempo_test.cpp
    LIBRARIES ks::analysis)
# ks::analysis's private headers, such as tempo.h.
target_include_directories(ks_analysis_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/analysis)

# The tempo and the grid, on detection functions long enough to have beats,
# which the analyzer's own fuzz target never makes (specs/bpm-tuning/spec.md
# requirement 5). At about 45 inputs a second under the fuzz preset, 3,000 take
# about a minute.
include(KsFuzz)
ks_add_fuzz_target(ks_tempo_fuzz
    SOURCES analysis/tempo_fuzz.cpp
    RUNS 3000
    LIBRARIES ks::analysis)
if(TARGET ks_tempo_fuzz)
    target_include_directories(ks_tempo_fuzz PRIVATE ${PROJECT_SOURCE_DIR}/src/analysis)
endif()

ks_add_test(ks_library_app_tests
    SOURCES
        library_app/options_test.cpp
        library_app/run_test.cpp
    LIBRARIES ks::library_app)

ks_add_test(ks_hash_check_app_tests
    SOURCES
        hash_check/report_test.cpp
        hash_check/shapes_test.cpp
    LIBRARIES ks::decode ks::hash_check_app)
# The shapes' bytes and the fuzz checks, from the acceptance tests' helpers.
target_include_directories(ks_hash_check_app_tests PRIVATE acceptance/hash-check)

ks_add_test(ks_engine_app_tests
    SOURCES engine_app/segment_track_test.cpp
            engine_app/keep_awake_test.cpp
            engine_app/options_test.cpp
    LIBRARIES ks::engine_app)

ks_add_test(ks_supervisor_tests
    SOURCES supervisor/log_dir_test.cpp
            supervisor/log_file_test.cpp
            supervisor/run_logs_test.cpp
            supervisor/keep_awake_test.cpp
            supervisor/library_jobs_test.cpp
            supervisor/show_window_test.cpp
            supervisor/signals_test.cpp
            supervisor/ui_options_test.cpp
    LIBRARIES ks::supervisor)
# ks::supervisor's private headers, library_jobs.h and show_window.h.
target_include_directories(ks_supervisor_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/src/apps/supervisor)
# run_logs_test.cpp runs the real engine to a starting failure, and
# signals_test.cpp runs kool_spin.
target_compile_definitions(ks_supervisor_tests PRIVATE
    KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
    KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>")
add_dependencies(ks_supervisor_tests kool_spin ks-engine ks-worker)

ks_add_test(ks_worker_app_tests
    SOURCES worker_app/run_test.cpp
    LIBRARIES ks::decode ks::dsp ks::ipc ks::supervisor ks::tags TagLib::tag)
# The acceptance tests' helpers for processes, and for tagged files.
target_include_directories(ks_worker_app_tests PRIVATE
    acceptance/decode-worker
    acceptance/processes
    acceptance/read-job
    acceptance/segments
    acceptance/socket-protocol)
target_compile_definitions(ks_worker_app_tests PRIVATE
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
    KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
    KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
    KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>"
    KS_READ_TEST_DATA="${PROJECT_SOURCE_DIR}/tests/acceptance/read-job/data"
    KS_DECODE_TEST_DATA="${PROJECT_SOURCE_DIR}/tests/acceptance/decode-worker/data")
add_dependencies(ks_worker_app_tests ks-worker)

ks_add_test(ks_ui_model_tests
    SOURCES
        ui_model/controls_test.cpp
        ui_model/frame_stats_test.cpp
        ui_model/overview_test.cpp
        ui_model/seeker_test.cpp
        ui_model/transport_test.cpp
    LIBRARIES ks::ui_model)

if(KS_BUILD_UI)
    ks_add_test(ks_ui_tests
        SOURCES ui/log_test.cpp
                ui/run_test.cpp
        LIBRARIES ks::ipc ks::ui)
    # ks::ui's private headers, such as log.h.
    target_include_directories(ks_ui_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/ui)
endif()

ks_add_test(ks_tone_tests
    SOURCES
        tone/options_test.cpp
        tone/tone_generator_test.cpp
        tone/tone_player_test.cpp
    LIBRARIES ks::tone)

# ks-tone itself, end to end, without audio hardware.
add_test(NAME ks-tone.plays_on_null_backend COMMAND ks-tone --backend null)
set_tests_properties(ks-tone.plays_on_null_backend PROPERTIES
    PASS_REGULAR_EXPRESSION "Playing on Null:.*Done: [1-9][0-9]* frames, peak -20.0 dBFS")
add_test(NAME ks-tone.rejects_unknown_arguments COMMAND ks-tone --bogus)
set_tests_properties(ks-tone.rejects_unknown_arguments PROPERTIES
    PASS_REGULAR_EXPRESSION "unexpected argument '--bogus'")

# Acceptance tests, one directory per feature, labeled 'acceptance'.
add_subdirectory(acceptance)

# The window with the acceptance tests' stand-in for kool_spin, whose headers
# need the same folders and programs' paths as those tests.
if(KS_BUILD_UI)
    ks_add_test(ks_ui_window_tests
        SOURCES ui/analyst_test.cpp ui/keys_test.cpp
        LIBRARIES ks::analysis_results ks::client ks::decode ks::ipc ks::supervisor ks::ui)
    set(from ks_waveform_window_acceptance_tests)
    target_include_directories(ks_ui_window_tests PRIVATE
        $<TARGET_PROPERTY:${from},INCLUDE_DIRECTORIES>)
    target_compile_definitions(ks_ui_window_tests PRIVATE
        $<TARGET_PROPERTY:${from},COMPILE_DEFINITIONS>)

    # The window with a session that the test makes up, which needs no socket.
    ks_add_test(ks_ui_controls_tests
        SOURCES ui/controls_test.cpp ui/seeking_test.cpp ui/sender_test.cpp
        LIBRARIES
            ks::analysis_results
            ks::client
            ks::decode
            ks::ipc
            ks::supervisor
            ks::ui
            ks::ui_model
            Qt6::GuiPrivate)
    set(from ks_deck_views_panels_acceptance_tests)
    target_include_directories(ks_ui_controls_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/src/ui
        $<TARGET_PROPERTY:${from},INCLUDE_DIRECTORIES>)
    target_compile_definitions(ks_ui_controls_tests PRIVATE
        $<TARGET_PROPERTY:${from},COMPILE_DEFINITIONS>)
endif()

# Guardrail: prove the protected-path hook and CI check work (docs/process.md).
add_test(NAME guardrail.protected_paths
    COMMAND bash "${PROJECT_SOURCE_DIR}/tests/guardrails/protected_paths_test.sh")

# Guardrail: prove RealtimeSanitizer reports real-time violations. The canary
# is built in every preset, so it is always compiled and linted, but it is
# registered as a test only in the rtsan preset, where each mode must produce
# a RealtimeSanitizer report. Other presets have nothing that could detect it.
add_executable(ks_rtsan_canary guardrails/rtsan_canary.cpp)
target_link_libraries(ks_rtsan_canary PRIVATE ks::core ks::warnings)

if(KS_SANITIZER STREQUAL "rtsan")
    add_test(NAME guardrail.rtsan_reports_allocation COMMAND ks_rtsan_canary allocate)
    add_test(NAME guardrail.rtsan_reports_locking COMMAND ks_rtsan_canary lock)
    # Pass only on the expected report; the exit code is ignored.
    set_tests_properties(guardrail.rtsan_reports_allocation PROPERTIES
        PASS_REGULAR_EXPRESSION "Intercepted call to real-time unsafe function `malloc` in real-time context")
    set_tests_properties(guardrail.rtsan_reports_locking PROPERTIES
        PASS_REGULAR_EXPRESSION "Intercepted call to real-time unsafe function `pthread_mutex_lock` in real-time context")
endif()

# Guardrail: prove that a [hardware] test skips itself unless tools/hardware.sh
# runs it, and runs when it does (docs/process.md, "Timing: CI and the
# hardware tier"). The canary's one test fails once past the gate. It isn't
# discovered as a Catch2 test, so it has no 'hardware' label of its own, and
# the hardware preset never runs it.
add_executable(ks_hardware_canary guardrails/hardware_gate.cpp)
target_link_libraries(ks_hardware_canary PRIVATE ks::warnings Catch2::Catch2WithMain)
target_include_directories(ks_hardware_canary PRIVATE ${PROJECT_SOURCE_DIR}/tests/acceptance)
add_test(NAME guardrail.hardware_tests_skip_by_default
    COMMAND ${CMAKE_COMMAND} -E env --unset=KS_HARDWARE $<TARGET_FILE:ks_hardware_canary>)
# Catch2 exits with 4 when every test it ran was skipped.
set_tests_properties(guardrail.hardware_tests_skip_by_default PROPERTIES
    PASS_REGULAR_EXPRESSION "1 skipped")
# A build with a sanitizer skips them even when asked: it can't measure speed.
if(NOT KS_SANITIZER)
    add_test(NAME guardrail.hardware_tests_run_when_asked
        COMMAND ${CMAKE_COMMAND} -E env KS_HARDWARE=1 $<TARGET_FILE:ks_hardware_canary>)
    set_tests_properties(guardrail.hardware_tests_run_when_asked PROPERTIES
        PASS_REGULAR_EXPRESSION "past the hardware gate")
endif()

# Guardrail: prove that QML lint fails on a warning (specs/qt-build/spec.md
# requirement 16).
if(KS_BUILD_UI)
    find_package(Qt6 COMPONENTS QmlTools QUIET)
    add_test(NAME guardrail.qml_lint_fails_on_a_warning
        COMMAND bash "${PROJECT_SOURCE_DIR}/tests/guardrails/qml_lint_test.sh" $<TARGET_FILE:Qt6::qmllint>)
endif()
