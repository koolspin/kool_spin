# Acceptance tests for specs/scanner/spec.md: schema version 2, which files
# count, scanning with the fake reader (fake_reader.h), a scan killed at any
# moment, a rescan of 10,000 unchanged files, ks-library scan's command line,
# and ks-library scan against kool_spin. Each test uses library and music
# folders of its own, so they can run in parallel. Only
# ks_scanner_kool_spin_acceptance_tests starts kool_spin; the build loop's
# sandbox blocks those (CLAUDE.md).

# The helper the tests run: it scans with the fake reader, or writes a
# library's rows directly.
add_executable(ks_scanner_helper scanner_helper.cpp)
target_link_libraries(ks_scanner_helper PRIVATE ks::library ks::ipc ks::warnings)

# The tests that don't start kool_spin. They build on the library-core
# tests' helpers (library_support.h).
ks_add_test(ks_scanner_acceptance_tests
    SOURCES
        cli_test.cpp
        killed_test.cpp
        scan_test.cpp
        schema_test.cpp
        walk_test.cpp
    LIBRARIES ks::library ks::ipc ks::supervisor)
target_include_directories(ks_scanner_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)
target_compile_definitions(ks_scanner_acceptance_tests PRIVATE
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_SCANNER_HELPER_PATH="$<TARGET_FILE:ks_scanner_helper>")
add_dependencies(ks_scanner_acceptance_tests ks-library ks_library_helper ks_scanner_helper)

# The tests that start kool_spin, on the library-jobs tests' helpers and
# everything they build on, and the read-job tests' fixtures.
find_package(taglib CONFIG REQUIRED)
ks_add_test(ks_scanner_kool_spin_acceptance_tests
    SOURCES ks_library_scan_test.cpp
    LIBRARIES
        ks::client
        ks::decode
        ks::dsp
        ks::ipc
        ks::library
        ks::supervisor
        ks::tags
        ks::worker_app
        TagLib::tag)
target_include_directories(ks_scanner_kool_spin_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-jobs
    ${CMAKE_CURRENT_SOURCE_DIR}/../engine-restart
    ${CMAKE_CURRENT_SOURCE_DIR}/../track-loading
    ${CMAKE_CURRENT_SOURCE_DIR}/../logs
    ${CMAKE_CURRENT_SOURCE_DIR}/../client-rings
    ${CMAKE_CURRENT_SOURCE_DIR}/../processes
    ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol
    ${CMAKE_CURRENT_SOURCE_DIR}/../segments
    ${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker
    ${CMAKE_CURRENT_SOURCE_DIR}/../read-job
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)
target_compile_definitions(ks_scanner_kool_spin_acceptance_tests PRIVATE
    KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
    KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
    KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>"
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
    KS_FAKE_WORKER_PATH="$<TARGET_FILE:ks_fake_worker>"
    KS_FAKE_LIBRARY_WORKER_PATH="$<TARGET_FILE:ks_fake_library_worker>"
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_SCANNER_HELPER_PATH="$<TARGET_FILE:ks_scanner_helper>"
    KS_READ_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../read-job/data"
    KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
add_dependencies(ks_scanner_kool_spin_acceptance_tests
    kool_spin ks-engine ks-worker ks-library
    ks_process_probe ks_fake_worker ks_fake_library_worker ks_library_helper ks_scanner_helper)
