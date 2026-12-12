# Acceptance tests for specs/library-jobs/spec.md: the supervisor's library
# queue and worker pool, the worker's answer for a failing drive, the client
# library's start_read() and next_read(), and ks-library read. Each test uses
# its own runtime directory, so they can run in parallel.

find_package(taglib CONFIG REQUIRED)

ks_add_test(ks_library_jobs_acceptance_tests
    SOURCES
        read_test.cpp
        session_test.cpp
        supervisor_test.cpp
        worker_test.cpp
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

# The helpers these build on: the engine-restart tests' descriptor counts
# (restart_support.h), the track-loading tests' sessions (tracks_support.h) and
# everything they build on, the read-job tests' fixtures and tagging
# (read_support.h), and the library-core tests' runs of ks-library
# (library_support.h).
target_include_directories(ks_library_jobs_acceptance_tests PRIVATE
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

# A stand-in for ks-worker whose library jobs do what the file they read says.
# Without --library, it becomes the real one.
add_executable(ks_fake_library_worker fake_library_worker.cpp)
target_link_libraries(ks_fake_library_worker PRIVATE ks::ipc ks::warnings)
target_compile_definitions(ks_fake_library_worker PRIVATE
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>")
add_dependencies(ks_fake_library_worker ks-worker)

# The programs the tests run, and the fixtures. The helpers' headers name the
# programs of the tests they come from too.
target_compile_definitions(ks_library_jobs_acceptance_tests PRIVATE
    KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
    KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
    KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>"
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
    KS_FAKE_WORKER_PATH="$<TARGET_FILE:ks_fake_worker>"
    KS_FAKE_LIBRARY_WORKER_PATH="$<TARGET_FILE:ks_fake_library_worker>"
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_READ_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../read-job/data"
    KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
add_dependencies(ks_library_jobs_acceptance_tests
    kool_spin ks-engine ks-worker ks-library
    ks_process_probe ks_fake_worker ks_fake_library_worker ks_library_helper)
