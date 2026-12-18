// SPDX-License-Identifier: GPL-3.0-or-later
// specs/bpm-evaluation/spec.md, criteria "Results and baselines": the results
// file's round trip, the one-point rule, and damaged baselines.

#include <ks/analysis/grid.h>

#include "bpm_support.h"
#include "results.h"
#include <catch2/catch_test_macros.hpp>

#include <format>
#include <string>
#include <utility>
#include <vector>

namespace ks::bpm_evaluation {
namespace {

using test::replace_line;

/// `count` GiantSteps-like tracks, the first `right` right by both scores.
std::vector<TrackResult> tracks(int count, int right) {
    std::vector<TrackResult> made;
    for (int n = 0; n < count; ++n) {
        const bool is_right = n < right;
        made.push_back(
            TrackResult{.name = std::format("{:04}.LOFI", n),
                        .annotated = 128.0,
                        .found = is_right ? std::optional{127.93} : std::optional{85.33},
                        .scored = is_right ? std::optional{127.93} : std::optional{85.33},
                        .accuracy1 = is_right,
                        .accuracy2 = is_right,
                        .grid = std::nullopt});
    }
    return made;
}

Results synthetic_results() {
    std::vector<TrackResult> made{
        TrackResult{.name = "clicks-1",
                    .annotated = 60.37,
                    .found = 120.7412345,
                    .scored = 120.7412345,
                    .accuracy1 = false,
                    .accuracy2 = true,
                    .grid = false},
        TrackResult{.name = "breakbeat-2",
                    .annotated = 127.43,
                    .found = 127.4312,
                    .scored = 127.4312,
                    .accuracy1 = true,
                    .accuracy2 = true,
                    .grid = true},
        TrackResult{.name = "two-step-3",
                    .annotated = 169.42,
                    .found = std::nullopt,
                    .scored = std::nullopt,
                    .accuracy1 = false,
                    .accuracy2 = false,
                    .grid = false},
    };
    return tally("synthetic", 1, analysis::kDefaultBpmRange, std::move(made));
}

TEST_CASE("BPM: results round trip", "[bpm-evaluation]") {
    for (const Results& results :
         {synthetic_results(),
          tally("giantsteps", 3, analysis::BpmRange{.low = 87.5, .high = 175.0}, tracks(7, 3))}) {
        const std::string text = format_results(results);
        CAPTURE(text);
        const auto parsed = parse_results(text);
        REQUIRE(parsed.has_value());
        CHECK(format_results(*parsed) == text);
        CHECK(parsed->set == results.set);
        CHECK(parsed->beats_version == results.beats_version);
        CHECK(parsed->range == results.range);
        CHECK(parsed->accuracy1 == results.accuracy1);
        CHECK(parsed->accuracy2 == results.accuracy2);
        CHECK(parsed->grid == results.grid);
        REQUIRE(parsed->tracks.size() == results.tracks.size());
    }
    // The scores: in name order, and percentages in hundredths, rounded.
    const Results results = synthetic_results();
    CHECK(results.tracks.front().name == "breakbeat-2");
    CHECK(results.accuracy1 == 3333);
    CHECK(results.accuracy2 == 6667);
    CHECK(results.grid == 3333);
    CHECK(format_results(results).starts_with("kool_spin bpm-evaluation 1\n"
                                              "set synthetic\n"
                                              "beats-version 1\n"
                                              "range 60 175\n"
                                              "tracks 3\n"
                                              "accuracy1 33.33\n"
                                              "accuracy2 66.67\n"
                                              "grid 33.33\n"
                                              "track breakbeat-2 127.43 127.43 127.43 1 1 1\n"));
    CHECK(format_results(results).ends_with("track two-step-3 169.42 none none 0 0 0\n"));
}

TEST_CASE("BPM: comparing with a baseline", "[bpm-evaluation]") {
    const Results baseline = tally("giantsteps", 1, analysis::kDefaultBpmRange, tracks(10, 5));
    REQUIRE(baseline.accuracy1 == 5000);

    SECTION("the same") {
        const Comparison comparison = compare(baseline, baseline);
        CHECK(!comparison.incomparable);
        CHECK(comparison.regressions.empty());
        CHECK(!comparison.improved);
        CHECK(comparison.lines == std::vector<std::string>{"accuracy1: 50.00 -> 50.00 (+0.00)",
                                                           "accuracy2: 50.00 -> 50.00 (+0.00)"});
    }
    SECTION("1.00 point lower passes, 1.01 fails") {
        Results run = baseline;
        run.accuracy1 = 4900;
        run.accuracy2 = 4900;
        CHECK(compare(baseline, run).regressions.empty());
        run.accuracy1 = 4899;
        const Comparison comparison = compare(baseline, run);
        CHECK(comparison.regressions ==
              std::vector<std::string>{"regression: accuracy1 dropped by 1.01 points"});
        run.accuracy1 = 5000;
        run.accuracy2 = 4899;
        CHECK(compare(baseline, run).regressions ==
              std::vector<std::string>{"regression: accuracy2 dropped by 1.01 points"});
    }
    SECTION("the grid score counts too") {
        const Results synthetic = synthetic_results();
        Results run = synthetic;
        run.grid = synthetic.grid.value_or(0) - 101;
        CHECK(compare(synthetic, run).regressions ==
              std::vector<std::string>{"regression: grid dropped by 1.01 points"});
    }
    SECTION("tracks that changed") {
        const Results run = tally("giantsteps", 1, analysis::kDefaultBpmRange, tracks(10, 6));
        const Comparison comparison = compare(baseline, run);
        CHECK(comparison.improved);
        CHECK(comparison.regressions.empty());
        CHECK(comparison.lines == std::vector<std::string>{"accuracy1: 50.00 -> 60.00 (+10.00)",
                                                           "accuracy2: 50.00 -> 60.00 (+10.00)",
                                                           "better 0005.LOFI"});
        // The other way round: the better run as the baseline.
        const Results& earlier = run;
        const Results& later = baseline;
        const Comparison back = compare(earlier, later);
        CHECK(!back.improved);
        CHECK(back.lines.back() == "worse 0005.LOFI");
        CHECK(back.regressions.size() == 2);
    }
    SECTION("what can't be compared") {
        Results run = baseline;
        run.set = "synthetic";
        CHECK(compare(baseline, run).incomparable == "it's for the giantsteps set");
        run = baseline;
        run.range = {.low = 87.5, .high = 175.0};
        CHECK(compare(baseline, run).incomparable == "its range is 60-175");
        run = tally("giantsteps", 1, analysis::kDefaultBpmRange, tracks(11, 5));
        CHECK(compare(baseline, run).incomparable == "its tracks aren't the run's");
        run = baseline;
        run.tracks.back().name = "9999.LOFI";
        CHECK(compare(baseline, run).incomparable == "its tracks aren't the run's");
    }
    SECTION("another beats version is only noted") {
        Results run = baseline;
        run.beats_version = 2;
        const Comparison comparison = compare(baseline, run);
        CHECK(!comparison.incomparable);
        CHECK(comparison.note == "the baseline is for beats version 1");
        CHECK(comparison.regressions.empty());
    }
}

TEST_CASE("BPM: a damaged baseline", "[bpm-evaluation]") {
    const std::string good = format_results(synthetic_results());
    REQUIRE(parse_results(good).has_value());

    // Each damage, and the line it must be reported at.
    const std::vector<std::pair<std::string, int>> damaged{
        // A line missing.
        {replace_line(good, 3, std::nullopt), 3},
        {replace_line(good, 11, std::nullopt), 11},
        // A line repeated.
        {replace_line(good, 2, "set synthetic\nset synthetic"), 3},
        {replace_line(good, 9,
                      "track breakbeat-2 127.43 127.43 127.43 1 1 1\n"
                      "track breakbeat-2 127.43 127.43 127.43 1 1 1"),
         10},
        // A field that doesn't parse.
        {replace_line(good, 3, "beats-version one"), 3},
        {replace_line(good, 4, "range 60 abc"), 4},
        {replace_line(good, 5, "tracks -3"), 5},
        {replace_line(good, 6, "accuracy1 33.3"), 6},
        {replace_line(good, 9, "track breakbeat-2 127.43 fast 127.43 1 1 1"), 9},
        {replace_line(good, 9, "track breakbeat-2 127.43 127.43 127.43 1 2 1"), 9},
        {replace_line(good, 9, "track breakbeat-2 127.43 127.43 127.43 1 1"), 9},
        {replace_line(good, 2, "set ballroom"), 2},
        {replace_line(good, 4, "range 100 150"), 4},
        // A percentage outside 0 to 100.
        {replace_line(good, 7, "accuracy2 100.01"), 7},
        // Track lines out of order.
        {replace_line(replace_line(good, 9, "track zzz 127.43 127.43 127.43 1 1 1"), 10,
                      "track clicks-1 60.37 120.74 120.74 0 1 0"),
         10},
        // Scores that aren't the tracks'.
        {replace_line(good, 6, "accuracy1 66.67"), 6},
        // Anything after the last track, or no last newline.
        {good + "track zzzz 1.00 none none 0 0 0\n", 12},
        {good.substr(0, good.size() - 1), 11},
        // Not a results file.
        {replace_line(good, 1, "kool_spin bpm-evaluation 2"), 1},
        {std::string{}, 1},
    };
    for (const auto& [text, line] : damaged) {
        CAPTURE(text);
        const auto parsed = parse_results(text);
        REQUIRE(!parsed.has_value());
        CHECK(parsed.error().starts_with(std::format("line {}: ", line)));
    }
}

} // namespace
} // namespace ks::bpm_evaluation
