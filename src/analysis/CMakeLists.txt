# The analyzers (specs/analysis-job/spec.md requirements 1 to 11), in two
# libraries:
# - ks::analysis_results: what an analysis finds, folding a grid into a BPM
#   range, and the analyzers' versions. No dependencies, so that ks-library,
#   and the UI later, can use them without the analyzers.
# - ks::analysis: the analyzers themselves, on qm-dsp and libebur128, which
#   stay private. Only workers link it (ADR 0002).
# Neither does any I/O: they take samples, so that tests can feed them
# signals.

add_library(ks_analysis_results STATIC
    grid.cpp)
add_library(ks::analysis_results ALIAS ks_analysis_results)

target_sources(ks_analysis_results PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/analysis/grid.h
        include/ks/analysis/results.h
        include/ks/analysis/versions.h)

target_link_libraries(ks_analysis_results
    PUBLIC ks::ipc
    PRIVATE ks::warnings)

add_library(ks_analysis STATIC
    analyzer.cpp
    grid_fit.cpp
    tempo.cpp)
add_library(ks::analysis ALIAS ks_analysis)

target_sources(ks_analysis PUBLIC
    FILE_SET HEADERS
    BASE_DIRS include
    FILES
        include/ks/analysis/analyzer.h)

find_package(Ebur128 REQUIRED)
target_link_libraries(ks_analysis
    PUBLIC ks::analysis_results
    PRIVATE ks::qm_dsp Ebur128::ebur128 ks::warnings)
