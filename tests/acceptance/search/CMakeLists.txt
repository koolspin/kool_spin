# Acceptance tests for specs/search/spec.md: schema version 3 and the index,
# the query and its results, the synthetic library generator, ks-library
# search's command line, the query's fuzz target, and the [hardware] timing
# of a search over 100,000 files. Each test uses a library folder of its own,
# so they can run in parallel. None starts kool_spin, so they all run in the
# build loop's sandbox.

# The generator's helper program: writes a synthetic library, so that the
# maintainer can try ks-library search on it.
add_executable(ks_search_generator search_generator.cpp)
target_link_libraries(ks_search_generator PRIVATE ks::library ks::ipc ks::warnings)

# The tests build on the library-core tests' helpers (library_support.h), and
# one scans with the scanner tests' fake reader (scanner_support.h).
ks_add_test(ks_search_acceptance_tests
    SOURCES
        cli_test.cpp
        generator_test.cpp
        schema_test.cpp
        search_test.cpp
        timing_test.cpp
    LIBRARIES ks::library ks::ipc ks::supervisor)
target_include_directories(ks_search_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core
    ${CMAKE_CURRENT_SOURCE_DIR}/../scanner)
target_compile_definitions(ks_search_acceptance_tests PRIVATE
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>"
    KS_SCANNER_HELPER_PATH="$<TARGET_FILE:ks_scanner_helper>")
add_dependencies(ks_search_acceptance_tests ks-library ks_library_helper ks_scanner_helper
    ks_search_generator)

# The query's fuzz target, run under the fuzz preset only: each input is a
# query, searched for in a small generated library.
file(GLOB query_seeds CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/query-seeds/*")
ks_add_fuzz_target(ks_search_query_fuzz
    SOURCES search_query_fuzz.cpp
    RUNS 200000
    LIBRARIES ks::library ks::ipc
    SEED_INPUTS ${query_seeds})
