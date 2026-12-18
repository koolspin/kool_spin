# The BPM evaluation (specs/bpm-evaluation/spec.md): ks_bpm_eval, which
# analyzes the synthetic set or GiantSteps in its own process and scores the
# grids; the scoring, the generator, the annotations, and the baselines; and
# their tests. All of it is protected, so that tuning the analyzer can't change
# what it's measured against. None of it starts kool_spin.

# Everything but main(), so that the tests can use it.
add_library(ks_bpm_evaluation STATIC
    evaluate.cpp
    results.cpp
    scoring.cpp
    synthetic.cpp)
target_include_directories(ks_bpm_evaluation PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(ks_bpm_evaluation
    PUBLIC ks::analysis ks::decode ks::ipc
    PRIVATE ks::warnings)

add_executable(ks_bpm_eval main.cpp)
target_link_libraries(ks_bpm_eval PRIVATE ks_bpm_evaluation ks::warnings)
target_compile_definitions(ks_bpm_eval PRIVATE
    KS_BPM_EVALUATION_DATA="${CMAKE_CURRENT_SOURCE_DIR}")

ks_add_test(ks_bpm_evaluation_acceptance_tests
    SOURCES
        baseline_test.cpp
        program_test.cpp
        scoring_test.cpp
        synthetic_test.cpp
    LIBRARIES ks_bpm_evaluation ks::library ks::supervisor)
# The library-core tests' helpers run a program (library_support.h).
target_include_directories(ks_bpm_evaluation_acceptance_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../library-core)
target_compile_definitions(ks_bpm_evaluation_acceptance_tests PRIVATE
    KS_BPM_EVAL_PATH="$<TARGET_FILE:ks_bpm_eval>"
    KS_BPM_EVALUATION_DATA="${CMAKE_CURRENT_SOURCE_DIR}"
    KS_LIBRARY_PATH="$<TARGET_FILE:ks-library>"
    KS_LIBRARY_HELPER_PATH="$<TARGET_FILE:ks_library_helper>")
add_dependencies(ks_bpm_evaluation_acceptance_tests ks_bpm_eval)

# The synthetic gate, on every pull request (requirement 18), in builds without
# a sanitizer only: under one, the analyzer is tested by the analysis-job tests
# and fuzzed, and the set would take too long. Its timeout only catches a hang.
if(NOT KS_SANITIZER)
    ks_acceptance_test("BPM: the synthetic set"
        EXIT 0
        EXPECT "^set synthetic$"
        COMMAND $<TARGET_FILE:ks_bpm_eval> synthetic
                --baseline ${CMAKE_CURRENT_SOURCE_DIR}/baseline/synthetic.txt)
    set_tests_properties("BPM: the synthetic set" PROPERTIES TIMEOUT 1800)
endif()
