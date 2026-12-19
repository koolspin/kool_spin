# Acceptance tests for specs/read-job/spec.md: the audio hash, the tags, the
# messages, and ks-worker's read job, with the test as its supervisor. data/
# holds small audio fixtures, made by data/make.sh with the ffmpeg
# command-line tool, and the tag reader's seed corpus. Each test that writes
# files uses its own temporary directory, so they can run in parallel.

find_package(taglib CONFIG REQUIRED)

# The hash, the tags, and the messages, in the test's process.
ks_add_test(ks_read_job_acceptance_tests
    SOURCES
        identity_test.cpp
        messages_test.cpp
        tags_test.cpp
    LIBRARIES ks::decode ks::dsp ks::ipc ks::tags TagLib::tag)

# ks-worker's read job, as a process.
ks_add_test(ks_read_worker_acceptance_tests
    SOURCES worker_test.cpp
    LIBRARIES ks::decode ks::dsp ks::ipc ks::supervisor ks::tags TagLib::tag)

foreach(target ks_read_job_acceptance_tests ks_read_worker_acceptance_tests)
    # The decode-worker tests' helpers (decode_support.h) and fixtures, the
    # segments tests' temporary directories (segments_support.h), and, for
    # the process tests, the processes tests' helpers (processes_support.h),
    # the socket-protocol tests' (protocol_support.h), and the hardware tier's
    # (in tests/acceptance/).
    target_include_directories(${target} PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker
        ${CMAKE_CURRENT_SOURCE_DIR}/../segments
        ${CMAKE_CURRENT_SOURCE_DIR}/../processes
        ${CMAKE_CURRENT_SOURCE_DIR}/../socket-protocol)
    target_compile_definitions(${target} PRIVATE
        KS_READ_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data"
        KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
endforeach()

# The programs the process tests run. processes_support.h names the
# processes tests' programs too.
target_compile_definitions(ks_read_worker_acceptance_tests PRIVATE
    KS_WORKER_PATH="$<TARGET_FILE:ks-worker>"
    KS_KOOL_SPIN_PATH="$<TARGET_FILE:kool_spin>"
    KS_ENGINE_PATH="$<TARGET_FILE:ks-engine>"
    KS_PROBE_PATH="$<TARGET_FILE:ks_process_probe>")
add_dependencies(ks_read_worker_acceptance_tests ks-worker kool_spin ks-engine ks_process_probe)

# The tag reader's fuzz target, run under the fuzz preset only, from the
# tagged tones in data/corpus.
file(GLOB tag_reader_seeds CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/data/corpus/*")
ks_add_fuzz_target(ks_tag_reader_fuzz
    SOURCES tag_reader_fuzz.cpp
    RUNS 1000000
    LIBRARIES ks::decode ks::ipc ks::tags
    SEED_INPUTS ${tag_reader_seeds})
