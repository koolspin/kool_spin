# Acceptance tests for specs/bpm-tuning/spec.md: the analyzer's scores on the
# tuning half of GiantSteps and on the synthetic set, its beats on a tempo that
# changes, its version, and the evaluation's range. They call the evaluation
# (tests/acceptance/bpm-evaluation/) in the test's process, and none starts
# kool_spin.

ks_add_test(ks_bpm_tuning_acceptance_tests
    SOURCES beats_test.cpp
    LIBRARIES ks::analysis ks_bpm_evaluation)

# The scores, in builds without a sanitizer only: under one, the sets would
# take too long.
if(NOT KS_SANITIZER)
    ks_add_test(ks_bpm_tuning_scores_acceptance_tests
        SOURCES scores_test.cpp
        LIBRARIES ks_bpm_evaluation)
    target_compile_definitions(ks_bpm_tuning_scores_acceptance_tests PRIVATE
        KS_BPM_EVALUATION_DATA="${CMAKE_CURRENT_SOURCE_DIR}/../bpm-evaluation")
endif()
