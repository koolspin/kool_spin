# ks-worker: the worker, started by kool_spin for each track it loads
# (specs/decode-worker/spec.md), and for each library job
# (specs/read-job/spec.md, specs/analysis-job/spec.md).

# The library holds everything except argument handling, so tests can use it.
add_library(ks_worker_app STATIC
    analyze.cpp
    options.cpp
    read.cpp
    run.cpp)
add_library(ks::worker_app ALIAS ks_worker_app)

target_sources(ks_worker_app PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/worker_app/analyze.h
        include/ks/worker_app/options.h
        include/ks/worker_app/read.h
        include/ks/worker_app/run.h)

target_link_libraries(ks_worker_app
    PUBLIC ks::analysis ks::decode ks::ipc ks::tags
    PRIVATE ks::warnings)

add_executable(ks-worker main.cpp)
target_link_libraries(ks-worker PRIVATE ks::worker_app ks::warnings)

# Next to kool_spin and ks-engine (specs/decode-worker/spec.md requirement
# 15).
set_target_properties(ks-worker PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
