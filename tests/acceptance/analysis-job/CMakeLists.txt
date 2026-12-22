# Acceptance tests for specs/analysis-job/spec.md: the analyzers, the
# messages and the analysis segment, ks-worker's analysis job with the test as
# its supervisor, kool_spin's side, and ks-library analyze-file. data/ holds
# the one fixture, made by data/make.sh with the ffmpeg command-line tool.
# Each test that writes files uses its own temporary directory, so they can
# run in parallel.

find_package(taglib CONFIG REQUIRED)

# The analyzers, the messages, the segment, and the fuzz targets' checks, in
# the test's process.
ks_add_test(ks_analysis_job_acceptance_tests
    SOURCES
        analyzer_test.cpp
        fuzz_checks_test.cpp
        messages_test.cpp
    LIBRARIES ks::analysis ks::client ks::decode ks::dsp ks::ipc ks::worker_app TagLib::tag)

# ks-worker's analysis job, as a process.
ks_add_test(ks_analysis_worker_acceptance_tests
    SOURCES worker_test.cpp
    LIBRARIES
        ks::analysis ks::decode ks::dsp ks::ipc ks::supervisor ks::tags ks::worker_app TagLib::tag)

# kool_spin's side, and ks-library analyze-file.
ks_add_test(ks_analysis_supervisor_acceptance_tests
    SOURCES
        analyze_file_test.cpp
        supervisor_test.cpp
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

# The helpers these build on: the decode-worker tests' (decode_support.h) and
# fixtures, the segments tests' temporary directories, the processes and
# socket-protocol tests' helpers, the read-job tests' fixtures, the
# hardware tier's helpers (in tests/acceptance/), and, for
# kool_spin, the track-loading tests' sessions and what they build on, the
# engine-restart tests' descriptor counts, and the library-core tests' runs of
# ks-library.
foreach(target
        ks_analysis_job_acceptance_tests
        ks_analysis_worker_acceptance_tests
        ks_analysis_supervisor_acceptance_tests)
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker
        ${CMAKE_CURRENT_SOURCE_DIR}/../segments
        ${CMAKE_CURRENT_SOURCE_DIR}/../processes
        ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol
        ${CMAKE_CURRENT_SOURCE_DIR}/../read-job
        ${CMAKE_CURRENT_SOURCE_DIR}/../track-loading
        ${CMAKE_CURRENT_SOURCE_DIR}/../logs
        ${CMAKE_CURRENT_SOURCE_DIR}/../client-rings
        ${CMAKE_CURRENT_SOURCE_DIR}/../engine-restart
        ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)
    target_compile_definitions(${target} PRIVATE
        KS_ANALYSIS_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
        KS_READ_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../read-job/data"
        KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
endforeach()

# A stand-in for ks-worker whose library jobs do what the file they read says.
# Without --library, it becomes the real one.
add_executable(ks_fake_analysis_worker fake_analysis_worker.cpp)
target_link_libraries(ks_fake_analysis_worker PRIVATE ks::analysis_results ks::ipc ks::warnings)
target_compile_definitions(ks_fake_analysis_worker PRIVATE
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>")
add_dependencies(ks_fake_analysis_worker ks-worker)

# The programs the process tests run. The helpers' headers name the programs
# of the tests they come from too.
foreach(target ks_analysis_worker_acceptance_tests ks_analysis_supervisor_acceptance_tests)
    target_compile_definitions(${target} PRIVATE
        KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
        KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
        KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
        KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>"
        KS_FAKE_WORKER_PATH="$<TARGET_FILE:ks_fake_worker>"
        KS_FAKE_ANALYSIS_WORKER_PATH="$<TARGET_FILE:ks_fake_analysis_worker>"
        KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
        KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>")
    add_dependencies(${target}
        kool_spin ks-engine ks-worker ks-library
        ks_process_probe ks_fake_worker ks_fake_analysis_worker ks_library_helper)
endforeach()

# The fuzz targets, run under the fuzz preset only.
# Each input builds an analyzer, at about 220 inputs a second under the fuzz
# preset, so it runs 50,000 (specs/analysis-job/spec.md requirement 31).
ks_add_fuzz_target(ks_analyzer_fuzz
    SOURCES analyzer_fuzz.cpp
    RUNS 50000
    LIBRARIES ks::analysis ks::client ks::ipc)
ks_add_fuzz_target(ks_analysis_segment_fuzz
    SOURCES analysis_segment_fuzz.cpp
    RUNS 1000000
    LIBRARIES ks::analysis ks::client ks::ipc)
