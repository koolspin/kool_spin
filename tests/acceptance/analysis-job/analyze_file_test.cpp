// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-job/spec.md: ks-library analyze-file
// (requirements 27 and 28), against kool_spin.

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/decode/identity.h>
#include <ks/ipc/analysis_segment.h>

#include "analysis_support.h"
#include "jobs_support.h"
#include "library_support.h"
#include "read_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace test = ks::analysis_job::test;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::RunOptions;
using ks::track_loading::test::kWorkerPath;
using ks::track_loading::test::Session;

/// `text` with its control characters as `\xNN`, as ks-library read prints
/// them.
std::string escaped(std::string_view text) {
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20U || byte == 0x7FU) {
            out += std::format("\\x{:02X}", byte);
        } else {
            out += c;
        }
    }
    return out;
}

/// `ms` milliseconds as minutes, seconds, and milliseconds: 5:00.000.
std::string duration(std::uint64_t ms) {
    return std::format("{}:{:02}.{:03}", ms / 60'000, (ms / 1'000) % 60, ms % 1'000);
}

/// `frames` at `rate` in milliseconds, rounded to the nearest.
std::uint64_t milliseconds_of(std::uint64_t frames, std::uint32_t rate) {
    return ((frames * 1'000) + (rate / 2)) / rate;
}

/// What ks-library analyze-file prints for the file at `path`, given as
/// `given` (requirement 28), from what the analyzers find in this process.
std::string expected_output(const fs::path& path, const std::string& given, bool beats,
                            bool waveform) {
    const test::Signal signal = test::decoded(path);
    const ks::analysis::Analysis found = test::analyze(signal);
    const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);
    std::string out =
        std::format("{}\n  hash: {:016x}{:016x}\n  audio: {} Hz, {} frames ({})\n", escaped(given),
                    identity.hash.high, identity.hash.low, signal.rate, found.frames,
                    duration(milliseconds_of(found.frames, signal.rate)));
    if (found.grid) {
        const ks::analysis::Grid folded =
            ks::analysis::fold(*found.grid, ks::analysis::kDefaultBpmRange);
        const auto frame = static_cast<std::uint64_t>(std::llround(folded.first_beat));
        const auto ms =
            static_cast<std::uint64_t>(std::llround(folded.first_beat * 1'000.0 / signal.rate));
        out += std::format("  grid: {:.2f} BPM, first beat at frame {} ({})", folded.bpm, frame,
                           duration(ms));
        if (folded.bpm != found.grid->bpm) {
            out += std::format("; as found {:.2f} BPM", found.grid->bpm);
        }
        out += "\n";
    } else {
        out += "  grid: none\n";
    }
    out += std::format("  beats: {}\n", found.beats.size());
    std::vector<std::string> loudness;
    if (found.loudness.integrated) {
        loudness.push_back(std::format("{:.1f} LUFS, range {:.1f} LU", *found.loudness.integrated,
                                       found.loudness.range));
    }
    if (found.loudness.true_peak) {
        loudness.push_back(std::format("true peak {:.1f} dBTP", *found.loudness.true_peak));
    }
    out += "  loudness: ";
    if (loudness.empty()) {
        out += "none";
    }
    for (std::size_t i = 0; i < loudness.size(); ++i) {
        out += (i == 0 ? "" : ", ") + loudness.at(i);
    }
    out += std::format("\n  waveform: {} points of {} frames\n", found.waveform.points.size(),
                       found.waveform.frames_per_point);
    if (beats) {
        std::size_t n = 1;
        for (const std::uint64_t beat : found.beats) {
            out += std::format("  beat {}: {}\n", n, beat);
            ++n;
        }
    }
    if (waveform) {
        std::size_t n = 1;
        for (const ks::ipc::WaveformPoint& point : found.waveform.points) {
            out += std::format("  point {}: {} {} {}\n", n, point.low, point.mid, point.high);
            ++n;
        }
    }
    return out;
}

/// A home folder of the test's own, so that a library folder made by mistake
/// shows there, and nowhere else.
RunOptions at_home(const Session& session) {
    return RunOptions{.cwd = session.dir(),
                      .env = {{"HOME", (session.dir() / "home").string()},
                              {"XDG_DATA_HOME", (session.dir() / "data").string()}}};
}

/// Runs `ks-library --runtime-dir <dir> analyze-file <args>...` against
/// `session`.
Finished run_analyze(const Session& session, const std::vector<std::string>& args) {
    std::vector<std::string> all{"--runtime-dir", session.dir().string(), "analyze-file"};
    all.insert(all.end(), args.begin(), args.end());
    return ks::library_core::test::run_library(session.dir(), all, at_home(session));
}

} // namespace

TEST_CASE("ks-library analyze-file", "[ks-library][analysis-job]") {
    const Session session{kWorkerPath};
    const fs::path drums = session.dir() / "drums.flac";
    fs::copy_file(test::fixture("drums.flac"), drums);
    const fs::path clicks = session.dir() / "clicks.wav";
    test::write_wav(clicks, test::click_track(87.0, 0.25, 20.0, 48'000));

    SECTION("the summary") {
        // The clicks are given relative to the working directory.
        const Finished run = run_analyze(session, {drums.string(), "clicks.wav"});
        CAPTURE(run.err, test::contents(session.kool_spin_log()));
        CHECK(run.status == 0);
        CHECK(run.err.empty());
        CHECK(run.out == expected_output(drums, drums.string(), false, false) +
                             expected_output(clicks, "clicks.wav", false, false));
    }

    SECTION("every beat and point") {
        const Finished run = run_analyze(session, {"--beats", "--waveform", drums.string()});
        CAPTURE(run.err);
        CHECK(run.status == 0);
        CHECK(run.out == expected_output(drums, drums.string(), true, true));
    }

    SECTION("a file that isn't music among them") {
        const fs::path notes = session.dir() / "notes.txt";
        ks::library_core::test::write_file(notes, "not music\n");
        const Finished run =
            run_analyze(session, {drums.string(), notes.string(), clicks.string()});
        CHECK(run.status == 1);
        CHECK(run.out == expected_output(drums, drums.string(), false, false) +
                             expected_output(clicks, clicks.string(), false, false));
        const std::vector<std::string> errors = lines_of(run.err);
        REQUIRE(errors.size() == 1);
        CHECK(errors.front().starts_with("ks-library: " + notes.string() + ": "));
    }
}

TEST_CASE("ks-library analyze-file: an invalid result", "[ks-library][analysis-job]") {
    const Session session{test::kFakeAnalysisWorkerPath};
    const test::FakeJob backwards =
        test::make_job(session.dir(), "backwards", {.end = "analyze-backwards"});
    const test::FakeJob good = test::make_job(session.dir(), "good", {.end = "analyze 120"});
    const Finished run = run_analyze(session, {backwards.file.string(), good.file.string()});
    CHECK(run.status == 1);
    const std::vector<std::string> errors = lines_of(run.err);
    REQUIRE(errors.size() == 1);
    CHECK(errors.front().starts_with("ks-library: " + backwards.file.string() +
                                     ": invalid analysis: "));
    // The good one is printed.
    CHECK(run.out.starts_with(good.file.string() + "\n"));
    CHECK(run.out.contains("  grid: 120.00 BPM, first beat at frame 0 (0:00.000)\n"));
}

TEST_CASE("ks-library analyze-file: the command line", "[ks-library][analysis-job]") {
    const ks::library_core::test::TempDir dir;
    for (const std::vector<std::string>& args :
         {std::vector<std::string>{"analyze-file", "--beats", "--beats", "a.flac"},
          std::vector<std::string>{"analyze-file", "--waveform", "--waveform", "a.flac"},
          std::vector<std::string>{"analyze-file"},
          std::vector<std::string>{"analyze-file", "--beats"},
          std::vector<std::string>{"analyze-file", ""},
          std::vector<std::string>{"--library-dir", dir.path().string(), "analyze-file",
                                   "a.flac"}}) {
        CAPTURE(args);
        const Finished run = ks::library_core::test::run_library(dir.path(), args, RunOptions{});
        CHECK(run.status == 2);
        CHECK(run.out.empty());
        CHECK(ks::library_core::test::all_prefixed(run.err));
    }
}
