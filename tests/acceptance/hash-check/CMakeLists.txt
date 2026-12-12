# Acceptance tests for specs/hash-check/spec.md: read_identity()'s packet
# observer, audio_end(), and ks-hash-check, run as a program on files the
# tests build from the read-job fixtures. Each test uses its own temporary
# directory, so they can run in parallel.

find_package(taglib CONFIG REQUIRED)
find_package(xxHash CONFIG REQUIRED)

ks_add_test(ks_hash_check_acceptance_tests
    SOURCES
        packets_test.cpp
        tool_test.cpp
    LIBRARIES
        ks::decode
        ks::dsp
        ks::hash_check_app
        ks::ipc
        ks::library
        ks::supervisor
        ks::tags
        TagLib::tag
        xxHash::xxhash)

# The helpers these build on: the read-job tests' fixtures (read_support.h),
# the decode-worker tests' sources and WAV writer (decode_support.h), the
# segments tests' temporary directories (segments_support.h), and the
# library-core tests' runs of a program (library_support.h).
target_include_directories(ks_hash_check_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../read-job
    ${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker
    ${CMAKE_CURRENT_SOURCE_DIR}/../segments
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)

# The program the tests run, and the fixtures. library_support.h names the
# library-core tests' programs too.
target_compile_definitions(ks_hash_check_acceptance_tests PRIVATE
    KS_HASH_CHECK_PATH="$<TARGET_FILE:ks-hash-check>"
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_READ_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../read-job/data"
    KS_DECODE_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../decode-worker/data")
add_dependencies(ks_hash_check_acceptance_tests ks-hash-check)

# The fuzz targets, under the fuzz preset only, from the read-job fixtures.
file(GLOB hash_check_seeds CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../read-job/data/tone*")
ks_add_fuzz_target(ks_end_tags_fuzz
    SOURCES end_tags_fuzz.cpp
    RUNS 1000000
    LIBRARIES ks::decode ks::hash_check_app
    SEED_INPUTS ${hash_check_seeds})
ks_add_fuzz_target(ks_shapes_fuzz
    SOURCES shapes_fuzz.cpp
    RUNS 1000000
    LIBRARIES ks::decode ks::hash_check_app
    SEED_INPUTS ${hash_check_seeds})
