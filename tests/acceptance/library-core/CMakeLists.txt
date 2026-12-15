# Acceptance tests for specs/library-core/spec.md: the library folder, the
# database's opening, migrations, and backups, the music-folder commands,
# ks-library's command line, and a writer killed at any moment. Each test uses
# library and music folders of its own, so they can run in parallel. None
# starts kool_spin, so they all run in the build loop's sandbox.

# The helper the tests run: it holds the writer's lock, or writes, migrates,
# or backs up until it's killed.
add_executable(ks_library_helper library_helper.cpp)
target_link_libraries(ks_library_helper PRIVATE ks::library ks::ipc ks::warnings)

ks_add_test(ks_library_core_acceptance_tests
    SOURCES
        backups_test.cpp
        cli_test.cpp
        database_test.cpp
        folders_test.cpp
        killed_test.cpp
        library_dir_test.cpp
    LIBRARIES ks::library ks::supervisor)

# The programs the tests run.
target_compile_definitions(ks_library_core_acceptance_tests PRIVATE
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>")
add_dependencies(ks_library_core_acceptance_tests ks-library ks_library_helper)

# ks-library's argument parser's fuzz target, run under the fuzz preset only,
# from a command line of each kind: arguments separated by NUL bytes.
file(GLOB args_seeds CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/args-seeds/*")
ks_add_fuzz_target(ks_library_args_fuzz
    SOURCES library_args_fuzz.cpp
    RUNS 1000000
    LIBRARIES ks::library_app
    SEED_INPUTS ${args_seeds})
# The search tests' check of a query's text (specs/search/spec.md).
if(TARGET ks_library_args_fuzz)
    target_include_directories(ks_library_args_fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../search)
endif()
