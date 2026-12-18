// SPDX-License-Identifier: GPL-3.0-or-later
// specs/bpm-evaluation/spec.md, criteria "The synthetic set": it's
// deterministic, its true beats are where its drums are, and the results
// don't depend on --jobs.

#include "synthetic.h"

#include "bpm_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ks::bpm_evaluation {
namespace {

using test::render;
using test::sample_hash;

TEST_CASE("BPM: the synthetic set is deterministic", "[bpm-evaluation]") {
    const std::vector<SyntheticTrack> tracks = synthetic_set();
    REQUIRE(tracks.size() == 48);
    REQUIRE(std::ranges::is_sorted(tracks, {}, &SyntheticTrack::name));

    // Each pattern's eight tracks: their tempos in its range, none whole, and
    // the rates, lengths, intros, and breakdowns of requirement 10.
    const std::map<std::string, std::pair<double, double>> ranges{
        {"clicks", {60.0, 180.0}},    {"four-floor", {118.0, 135.0}}, {"breakbeat", {125.0, 140.0}},
        {"two-step", {165.0, 178.0}}, {"half-time", {135.0, 150.0}},  {"downtempo", {80.0, 100.0}}};
    std::map<std::string, int> per_pattern;
    std::set<double> phases;
    for (const SyntheticTrack& track : tracks) {
        CAPTURE(track.name);
        const std::string pattern = pattern_name(track.pattern);
        REQUIRE(ranges.contains(pattern));
        const int n = std::stoi(track.name.substr(pattern.size() + 1)) - 1;
        CHECK(track.name == pattern + "-" + std::to_string(n + 1));
        CHECK(n >= 0);
        CHECK(n < 8);
        ++per_pattern[pattern];
        const auto [low, high] = ranges.at(pattern);
        CHECK(track.bpm >= low);
        CHECK(track.bpm <= high);
        CHECK(track.bpm != std::round(track.bpm));
        CHECK(track.rate == (n % 2 == 0 ? 44'100U : 48'000U));
        CHECK(track.seconds == ((n / 2) % 2 == 0 ? 30.0 : 120.0));
        CHECK(track.intro == (n == 3 || n == 7));
        CHECK(track.breakdown == (n == 2 || n == 6));
        CHECK(track.first_beat >= 0.0);
        CHECK(track.first_beat < track.period());
        // The same phase on every platform: the fourth track's is 0, not
        // almost a whole beat.
        const double phase = std::round(100.0 * track.first_beat / track.period());
        CHECK(phase == (13 + (29 * n)) % 100);
        phases.insert(phase);
    }
    for (const auto& [pattern, count] : per_pattern) {
        CAPTURE(pattern);
        CHECK(count == 8);
    }
    CHECK(per_pattern.size() == 6);
    // The first beats fall at different phases of the beat.
    CHECK(phases.size() >= 8);

    // The same samples each time a track is made, however they're read.
    for (const SyntheticTrack& track : tracks) {
        CAPTURE(track.name);
        const std::uint64_t whole = sample_hash(SyntheticSource{track}, track.frames(), 4'096);
        CHECK(sample_hash(SyntheticSource{track}, track.frames(), 100'000) == whole);
        // Frame by frame, which is slow, over the first 2 seconds.
        const std::uint64_t part = 2ULL * track.rate;
        CHECK(sample_hash(SyntheticSource{track}, part, 1) ==
              sample_hash(SyntheticSource{track}, part, 4'096));
    }
}

/// The beats of a bar that `pattern` sounds a kick or a click on.
std::set<int> sounded_beats(Pattern pattern) {
    std::set<int> sounded;
    for (const Hit& hit : pattern_hits(pattern)) {
        if ((hit.instrument == Instrument::Kick || hit.instrument == Instrument::Click) &&
            hit.position == std::floor(hit.position)) {
            sounded.insert(static_cast<int>(hit.position));
        }
    }
    return sounded;
}

/// The first frame from `from` to `to`, both included, whose left sample is
/// louder than 0.05; none if there isn't one.
std::optional<std::int64_t> first_loud(std::span<const float> samples, std::int64_t from,
                                       std::int64_t to) {
    for (std::int64_t f = from; f <= to; ++f) {
        if (std::abs(samples[static_cast<std::size_t>(f) * 2]) > 0.05F) {
            return f;
        }
    }
    return std::nullopt;
}

/// True if the left samples of frames `from` to `to`, `to` left out, are
/// all 0.
bool silent(std::span<const float> samples, std::int64_t from, std::int64_t to) {
    for (std::int64_t f = from; f < to; ++f) {
        if (samples[static_cast<std::size_t>(f) * 2] != 0.0F) {
            return false;
        }
    }
    return true;
}

/// The loudest left sample of frames `from` to `to`, `to` left out.
float loudest(std::span<const float> samples, std::size_t from, std::size_t to) {
    float most = 0.0F;
    for (std::size_t f = from; f < to; ++f) {
        most = std::max(most, std::abs(samples[f * 2]));
    }
    return most;
}

/// In the kicks and clicks alone, each beat in a drum section that the
/// pattern sounds begins a hit within 1 ms, after 2 ms of silence.
void check_onsets(const SyntheticTrack& track, std::span<const double> beats) {
    const std::set<int> sounded = sounded_beats(track.pattern);
    REQUIRE(!sounded.empty());
    const std::vector<float> hits = render(track, voice::kKick | voice::kClick);
    const double rate = track.rate;
    int checked = 0;
    for (std::size_t n = 0; n < beats.size(); ++n) {
        const auto beat = static_cast<std::int64_t>(n);
        if (!track.drums_in_bar(beat / 4) || !sounded.contains(static_cast<int>(beat % 4))) {
            continue;
        }
        const double frame = beats[n];
        const auto quiet_from = static_cast<std::int64_t>(std::floor(frame - (0.003 * rate)));
        const auto onset_from = static_cast<std::int64_t>(std::ceil(frame - (0.001 * rate)));
        const auto onset_to = static_cast<std::int64_t>(std::floor(frame + (0.001 * rate)));
        if (quiet_from < 0 || static_cast<std::uint64_t>(onset_to) >= track.frames()) {
            continue;
        }
        CAPTURE(n, frame);
        REQUIRE(silent(hits, quiet_from, onset_from));
        REQUIRE(first_loud(hits, onset_from, onset_to).has_value());
        ++checked;
    }
    CHECK(checked > 10);
}

/// In a click track, nothing but the noise floor between the clicks of a
/// drum section.
void check_click_gaps(const SyntheticTrack& track, std::span<const double> beats) {
    const std::vector<float> all = render(track);
    const double rate = track.rate;
    for (std::size_t n = 0; n + 1 < beats.size(); ++n) {
        if (!track.drums_in_bar(static_cast<std::int64_t>(n) / 4) ||
            !track.drums_in_bar(static_cast<std::int64_t>(n + 1) / 4)) {
            continue;
        }
        const auto from = static_cast<std::size_t>(std::ceil(beats[n] + (0.031 * rate)));
        const auto to = static_cast<std::size_t>(std::floor(beats[n + 1] - (0.001 * rate)));
        CAPTURE(n);
        REQUIRE(loudest(all, from, to) <= 0.0011F);
    }
}

TEST_CASE("BPM: the synthetic beats are true", "[bpm-evaluation]") {
    for (const SyntheticTrack& track : synthetic_set()) {
        CAPTURE(track.name);
        const std::vector<double> beats = true_beats(track);
        REQUIRE(!beats.empty());
        CHECK(beats.front() == track.first_beat * track.rate);
        CHECK(beats.back() < static_cast<double>(track.frames()));
        check_onsets(track, beats);
        if (track.pattern == Pattern::Clicks) {
            check_click_gaps(track, beats);
        }
    }
}

TEST_CASE("BPM: the results don't depend on --jobs", "[bpm-evaluation]") {
    const library_core::test::TempDir scratch;
    std::vector<std::string> args{"synthetic"};
    for (const char* name : {"clicks-1", "four-floor-1", "breakbeat-1", "two-step-1", "half-time-1",
                             "downtempo-1", "downtempo-2", "clicks-2"}) {
        args.emplace_back("--only");
        args.emplace_back(name);
    }
    std::vector<std::string> one = args;
    one.insert(one.begin(), {"--jobs", "1"});
    std::vector<std::string> eight = args;
    eight.insert(eight.begin(), {"--jobs", "8"});
    const auto first = test::run_eval(scratch.path(), one);
    const auto second = test::run_eval(scratch.path(), eight);
    CAPTURE(first.err, second.err);
    CHECK(first.status == 0);
    CHECK(second.status == 0);
    CHECK(first.out.find("tracks 8\n") != std::string::npos);
    CHECK(first.out == second.out);
}

} // namespace
} // namespace ks::bpm_evaluation
