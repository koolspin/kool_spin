# Acceptance tests for specs/analysis-storage/spec.md: schema version 4, the
# cache, analyzing with the fake analyst (fake_analyst.h), a run killed at any
# moment, ks-library analyze's command line, and ks-library analyze against
# kool_spin. Each test uses library, cache, and music folders of its own, so
# they can run in parallel. Only ks_analysis_storage_kool_spin_acceptance_tests
# starts kool_spin; the build loop's sandbox blocks those (CLAUDE.md).

# The helper the tests run: it scans with the scanner's fake reader, and
# analyzes with the fake analyst.
add_executable(ks_storage_helper storage_helper.cpp)
target_include_directories(ks_storage_helper PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../scanner)
target_link_libraries(ks_storage_helper PRIVATE ks::library ks::ipc ks::warnings)

# The tests that don't start kool_spin. They build on the scanner tests'
# helpers (scanner_support.h, fake_reader.h), the library-core tests'
# (library_support.h), and the hardware tier's (in tests/acceptance/).
ks_add_test(ks_analysis_storage_acceptance_tests
    SOURCES
        analyze_test.cpp
        cache_test.cpp
        cli_test.cpp
        fuzz_checks_test.cpp
        killed_test.cpp
        schema_test.cpp
    LIBRARIES ks::library ks::ipc ks::supervisor)
target_include_directories(ks_analysis_storage_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../scanner
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)
target_compile_definitions(ks_analysis_storage_acceptance_tests PRIVATE
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_SCANNER_HELPER_PATH="$<TARGET_FILE:ks_scanner_helper>"
    KS_STORAGE_HELPER_PATH="$<TARGET_FILE:ks_storage_helper>")
add_dependencies(ks_analysis_storage_acceptance_tests
    ks-library ks_library_helper ks_scanner_helper ks_storage_helper)

# The tests that start kool_spin, on the analysis-job tests' helpers and
# fixture, and everything they build on.
find_package(taglib CONFIG REQUIRED)
ks_add_test(ks_analysis_storage_kool_spin_acceptance_tests
    SOURCES ks_library_analyze_test.cpp
    LIBRARIES
        ks::analysis
        ks::client
        ks::decode
        ks::dsp
        ks::ipc
        ks::library
        ks::supervisor
        ks::tags
        TagLib::tag)
target_include_directories(ks_analysis_storage_kool_spin_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/..
    ${CMAKE_CURRENT_SOURCE_DIR}/../analysis-job
    ${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker
    ${CMAKE_CURRENT_SOURCE_DIR}/../segments
    ${CMAKE_CURRENT_SOURCE_DIR}/../processes
    ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol
    ${CMAKE_CURRENT_SOURCE_DIR}/../read-job
    ${CMAKE_CURRENT_SOURCE_DIR}/../track-loading
    ${CMAKE_CURRENT_SOURCE_DIR}/../logs
    ${CMAKE_CURRENT_SOURCE_DIR}/../client-rings
    ${CMAKE_CURRENT_SOURCE_DIR}/../engine-restart
    ${CMAKE_CURRENT_SOURCE_DIR}/../scanner
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)
target_compile_definitions(ks_analysis_storage_kool_spin_acceptance_tests PRIVATE
    KS_ANALYSIS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../analysis-job/data"
    KS_READ_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../read-job/data"
    KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data"
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
    KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
    KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
    KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>"
    KS_FAKE_WORKER_PATH="$<TARGET_FILE:ks_fake_worker>"
    KS_FAKE_ANALYSIS_WORKER_PATH="$<TARGET_FILE:ks_fake_analysis_worker>"
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_SCANNER_HELPER_PATH="$<TARGET_FILE:ks_scanner_helper>"
    KS_STORAGE_HELPER_PATH="$<TARGET_FILE:ks_storage_helper>")
add_dependencies(ks_analysis_storage_kool_spin_acceptance_tests
    kool_spin ks-engine ks-worker ks-library
    ks_process_probe ks_fake_worker ks_fake_analysis_worker
    ks_library_helper ks_scanner_helper ks_storage_helper)

# The fuzz target, run under the fuzz preset only.
ks_add_fuzz_target(ks_analysis_cache_fuzz
    SOURCES cache_fuzz.cpp
    RUNS 1000000
    LIBRARIES ks::library ks::ipc)
