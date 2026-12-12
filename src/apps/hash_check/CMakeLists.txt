# ks-hash-check: a developer's tool that checks whether retagging changes the
# audio hash of real files (specs/hash-check/spec.md). Outside the process
# model, like ks-tone and ks-harness: it never talks to kool_spin, and isn't
# installed.

find_package(taglib CONFIG REQUIRED)
find_package(xxHash CONFIG REQUIRED)

# The library holds everything except argument passing, so tests can use it.
add_library(ks_hash_check_app STATIC
    options.cpp
    report.cpp
    run.cpp
    shapes.cpp)
add_library(ks::hash_check_app ALIAS ks_hash_check_app)

target_sources(ks_hash_check_app PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/hash_check_app/options.h
        include/ks/hash_check_app/report.h
        include/ks/hash_check_app/run.h
        include/ks/hash_check_app/shapes.h)

target_link_libraries(ks_hash_check_app
    PUBLIC ks::decode
    PRIVATE TagLib::tag xxHash::xxhash ks::warnings)

add_executable(ks-hash-check main.cpp)
target_link_libraries(ks-hash-check PRIVATE ks::hash_check_app ks::warnings)
set_target_properties(ks-hash-check PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
