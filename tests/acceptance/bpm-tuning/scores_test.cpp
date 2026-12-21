// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/bpm-tuning/spec.md: the analyzer's scores on the
// tuning half of GiantSteps, on its slow tracks, and on the synthetic set.
// They call the evaluation in the test's process.
//
// GiantSteps' audio can't be committed, so the tests that need it skip
// themselves, saying so, where the tuning half's folder is missing, as in CI.
// They never analyze the held-out half (requirement 9).

#include <ks/analysis/grid.h>

#include "evaluate.h"
#include "results.h"
#include "scoring.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ks::bpm_evaluation;
using ks::analysis::BpmRange;
using ks::analysis::Grid;

const fs::path kData{KS_BPM_EVALUATION_DATA};
constexpr std::size_t kTuningTracks = 316;
constexpr std::size_t kSlowTracks = 37;

/// The folder that holds the tuning half's audio, or an empty path without
/// a home folder.
fs::path tuning_folder() {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): no other thread is running yet
    const char* home = std::getenv("HOME");
    return home == nullptr ? fs::path{} : fs::path{home} / ".cache/kool_spin-bpm/tuning";
}

/// Options for the tuning half, or a skipped test without its audio.
Options tuning_options() {
    Options options;
    options.set = Options::Set::GiantSteps;
    options.audio = tuning_folder();
    options.range = kEvaluationRange;
    options.jobs = std::clamp(std::thread::hardware_concurrency(), 1U, 64U);
    std::error_code error;
    if (options.audio.empty() || !fs::is_directory(options.audio, error)) {
        SKIP("the tuning half's audio isn't in " << options.audio.string());
    }
    return options;
}

/// The tracks that are right by Accuracy1 when their tempos, as found, are
/// folded into `range`.
std::size_t right_at(const Results& results, BpmRange range) {
    return static_cast<std::size_t>(
        std::ranges::count_if(results.tracks, [&](const TrackResult& track) {
            const auto grid = track.found.transform(
                [](double bpm) { return Grid{.bpm = bpm, .first_beat = 0.0}; });
            return accuracy1(scored_tempo(grid, range), track.annotated);
        }));
}

} // namespace

TEST_CASE("BPM tuning: the tuning half", "[bpm-tuning]") {
    Options options = tuning_options();
    options.part = Part::Tuning;
    const auto evaluation = evaluate(options, kData);
    REQUIRE(evaluation.has_value());
    CAPTURE(evaluation->failures);
    CHECK(evaluation->failures.empty());
    const Results& results = evaluation->results;
    REQUIRE(results.tracks.size() == kTuningTracks);
    const Hundredths wider =
        percentage(right_at(results, {.low = 60.0, .high = 180.0}), results.tracks.size());
    // In hundredths of a point.
    CAPTURE(results.accuracy1, wider, results.accuracy2);
    CHECK(results.accuracy1 >= 8000);
    CHECK(wider >= 8300);
    CHECK(results.accuracy2 >= 9500);
}

TEST_CASE("BPM tuning: slow tracks", "[bpm-tuning]") {
    // Tracks under 100 BPM, hip-hop among them, aren't shown at twice their
    // tempo in the app's default range.
    Options options = tuning_options();
    const auto annotations = read_annotations(kData / "giantsteps" / "annotations.tsv");
    REQUIRE(annotations.has_value());
    for (const Annotation& annotation : *annotations) {
        if (annotation.tempo && *annotation.tempo < 100.0 && part_of(annotation) == Part::Tuning) {
            options.only.push_back(annotation.name);
        }
    }
    REQUIRE(options.only.size() == kSlowTracks);
    options.range = ks::analysis::kDefaultBpmRange;
    const auto evaluation = evaluate(options, kData);
    REQUIRE(evaluation.has_value());
    CAPTURE(evaluation->failures);
    CHECK(evaluation->failures.empty());
    const Results& results = evaluation->results;
    REQUIRE(results.tracks.size() == kSlowTracks);
    std::vector<std::string> wrong;
    for (const TrackResult& track : results.tracks) {
        if (!track.accuracy1) {
            wrong.push_back(track.name);
        }
    }
    CAPTURE(wrong);
    CHECK(kSlowTracks - wrong.size() >= 32);
}

TEST_CASE("BPM tuning: the synthetic set", "[bpm-tuning]") {
    Options options;
    options.set = Options::Set::Synthetic;
    options.range = kEvaluationRange;
    options.jobs = std::clamp(std::thread::hardware_concurrency(), 1U, 64U);
    const auto evaluation = evaluate(options, kData);
    REQUIRE(evaluation.has_value());
    const Results& results = evaluation->results;
    REQUIRE(results.tracks.size() == 48);
    // In hundredths of a point.
    CAPTURE(results.accuracy1, results.accuracy2, results.grid.value_or(0));
    CHECK(results.accuracy1 >= 8300);
    CHECK(results.accuracy2 == 10000);
    REQUIRE(results.grid.has_value());
    CHECK(results.grid.value_or(0) >= 8300);
    // A track with a right tempo has a grid that stays on its beats.
    for (const TrackResult& track : results.tracks) {
        CAPTURE(track.name);
        CHECK((!track.accuracy1 || track.grid == std::optional{true}));
    }
}
