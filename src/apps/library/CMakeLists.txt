# ks-library: the command-line owner of the library database
# (specs/library-core/spec.md), and a client of kool_spin, which reads files for
# it (specs/library-jobs/spec.md).

# The library holds everything except argument passing, so tests can use it.
add_library(ks_library_app STATIC
    analyze.cpp
    analyze.h
    answering.cpp
    answering.h
    options.cpp
    read.cpp
    read.h
    run.cpp
    scan.cpp
    scan.h
    text.cpp
    text.h)
add_library(ks::library_app ALIAS ks_library_app)

target_sources(ks_library_app PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/library_app/options.h
        include/ks/library_app/run.h)

target_link_libraries(ks_library_app
    PUBLIC ks::library
    PRIVATE ks::analysis_results ks::client ks::ipc ks::warnings)

add_executable(ks-library main.cpp)
target_link_libraries(ks-library PRIVATE ks::library_app ks::warnings)

# Next to kool_spin (requirement 2).
set_target_properties(ks-library PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
