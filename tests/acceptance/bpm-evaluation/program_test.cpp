// SPDX-License-Identifier: GPL-3.0-or-later
// specs/bpm-evaluation/spec.md, criteria "The program": ks_bpm_eval's command
// line, a damaged baseline, and GiantSteps files, offline.

#include "bpm_support.h"
#include "evaluate.h"
#include "results.h"
#include "synthetic.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace ks::bpm_evaluation {
namespace {

namespace fs = std::filesystem;
using library_core::test::lines_of;
using library_core::test::TempDir;
using library_core::test::write_file;
using test::run_eval;

TEST_CASE("BPM: the command line", "[bpm-evaluation]") {
    const TempDir scratch;
    const fs::path file = scratch.path() / "a-file";
    write_file(file, "not a folder\n");
    const std::string baseline = (scratch.path() / "baseline.txt").string();

    const std::vector<std::vector<std::string>> errors{
        {},
        {"ballroom"},
        {"--unknown", "synthetic"},
        {"synthetic", "extra"},
        {"giantsteps"},
        {"giantsteps", file.string()},
        {"giantsteps", (scratch.path() / "missing").string()},
        {"giantsteps", scratch.path().string(), "extra"},
        {"--jobs", "0", "synthetic"},
        {"--jobs", "65", "synthetic"},
        {"--jobs", "four", "synthetic"},
        {"--jobs", "2", "--jobs", "2", "synthetic"},
        {"--range", "100-150", "synthetic"},
        {"--range", "60", "synthetic"},
        {"--range", "fast-slow", "synthetic"},
        {"--range", "60-175", "--range", "60-175", "synthetic"},
        {"--baseline", baseline, "--baseline", baseline, "synthetic"},
        {"--write", baseline, "--write", baseline, "synthetic"},
        {"--only", "nothing-1", "synthetic"},
        {"--only", "clicks-1", "--write", baseline, "synthetic"},
        {"--only", "clicks-1", "--baseline", baseline, "synthetic"},
        {"--part", "tuning", "synthetic"},
        {"--part", "both", "giantsteps", scratch.path().string()},
        {"--part", "tuning", "--part", "held-out", "giantsteps", scratch.path().string()},
        {"--part", "tuning", "--only", "1030011.LOFI", "giantsteps", scratch.path().string()},
        {"--part", "tuning", "--baseline", baseline, "giantsteps", scratch.path().string()},
        {"--part", "tuning", "--write", baseline, "giantsteps", scratch.path().string()},
        {"synthetic", "--jobs"},
        {"--help", "synthetic"},
    };
    for (const std::vector<std::string>& args : errors) {
        CAPTURE(args);
        const auto run = run_eval(scratch.path(), args);
        CAPTURE(run.err);
        CHECK(run.status == 2);
        CHECK(run.out.empty());
        const std::vector<std::string> lines = lines_of(run.err);
        REQUIRE(lines.size() == 1);
        CHECK(lines.front().starts_with("ks_bpm_eval: "));
    }

    const auto help = run_eval(scratch.path(), {"--help"});
    CHECK(help.status == 0);
    CHECK(help.out.starts_with("usage: ks_bpm_eval"));
    CHECK(help.err.empty());
}

TEST_CASE("BPM: the halves of GiantSteps", "[bpm-evaluation]") {
    // specs/bpm-tuning/spec.md requirement 12.
    const auto of = [](const char* md5) {
        return part_of(Annotation{.name = "1.LOFI", .tempo = 120.0, .md5 = md5});
    };
    CHECK(of("00000000000000000000000000000000") == Part::Tuning);
    CHECK(of("7fffffffffffffffffffffffffffffff") == Part::Tuning);
    CHECK(of("80000000000000000000000000000000") == Part::HeldOut);
    CHECK(of("ffffffffffffffffffffffffffffffff") == Part::HeldOut);

    // An empty folder: every track of the half fails, and none of the other
    // half is looked for.
    const TempDir scratch;
    const auto tuning =
        run_eval(scratch.path(), {"--part", "tuning", "giantsteps", scratch.path().string()});
    CHECK(tuning.status == 1);
    CHECK(lines_of(tuning.out).at(4) == "tracks 316");
    CHECK(lines_of(tuning.err).size() == 316);
    CHECK(tuning.err.find("failed 1030011.LOFI: ") == std::string::npos);
    const auto held_out =
        run_eval(scratch.path(), {"--part", "held-out", "giantsteps", scratch.path().string()});
    CHECK(held_out.status == 1);
    CHECK(lines_of(held_out.out).at(4) == "tracks 345");
    CHECK(held_out.err.find("failed 1030011.LOFI: ") != std::string::npos);
}

TEST_CASE("BPM: a damaged baseline is refused", "[bpm-evaluation]") {
    const TempDir scratch;
    const fs::path baseline = scratch.path() / "baseline.txt";
    const fs::path real = fs::path{test::kDataPath} / "baseline" / "synthetic.txt";
    const std::string text = library_core::test::bytes_of(real).value_or("");
    REQUIRE(!text.empty());
    write_file(baseline, test::replace_line(text, 6, "accuracy1 101.00"));
    // The baseline is read before anything is analyzed.
    const auto run = run_eval(scratch.path(), {"--baseline", baseline.string(), "synthetic"});
    CAPTURE(run.err);
    CHECK(run.status == 2);
    CHECK(run.out.empty());
    CHECK(run.err == "ks_bpm_eval: " + baseline.string() +
                         ": line 6: accuracy1 isn't a percentage from 0.00 to 100.00\n");
}

TEST_CASE("BPM: GiantSteps files", "[bpm-evaluation]") {
    // Three tracks of annotations.tsv, as click tracks at their tempos, in
    // WAV files named as their MP3s: the decoder goes by a file's contents.
    struct Annotated {
        const char* name;
        double tempo;
    };
    const std::vector<Annotated> annotated{
        {"1030011.LOFI", 127.0}, {"1068430.LOFI", 174.0}, {"1084996.LOFI", 142.0}};
    const TempDir scratch;
    const fs::path audio = scratch.path() / "audio";
    fs::create_directory(audio);
    for (const Annotated& track : annotated) {
        const SyntheticTrack clicks{.name = track.name,
                                    .pattern = Pattern::Clicks,
                                    .bpm = track.tempo,
                                    .rate = 44'100,
                                    .seconds = 30.0,
                                    .first_beat = 0.25,
                                    .intro = false,
                                    .breakdown = false};
        test::write_wav(audio / (std::string{track.name} + ".mp3"), clicks.rate,
                        test::render(clicks));
    }
    std::vector<std::string> args{"giantsteps", audio.string()};
    for (const Annotated& track : annotated) {
        args.emplace_back("--only");
        args.emplace_back(track.name);
    }
    const auto run = run_eval(scratch.path(), args);
    CAPTURE(run.out, run.err);
    CHECK(run.status == 0);
    CHECK(run.err.empty());
    const std::vector<std::string> lines = lines_of(run.out);
    CHECK(lines.at(1) == "set giantsteps");
    CHECK(lines.at(4) == "tracks 3");
    for (const Annotated& track : annotated) {
        CAPTURE(track.name);
        const std::string prefix = std::format("track {} {:.2f} ", track.name, track.tempo);
        const auto line = std::ranges::find_if(
            lines, [&](const std::string& each) { return each.starts_with(prefix); });
        REQUIRE(line != lines.end());
        // Found at the tempo, or half or twice it, which Accuracy2 accepts.
        double found = 0.0;
        std::string scored;
        int a1 = 0;
        int a2 = 0;
        std::istringstream fields{line->substr(prefix.size())};
        fields >> found >> scored >> a1 >> a2;
        const double ratio = found / track.tempo;
        CHECK((std::abs(ratio - 1.0) < 0.01 || std::abs(ratio - 0.5) < 0.005 ||
               std::abs(ratio - 2.0) < 0.02));
        CHECK(a2 == 1);
    }

    // A track whose file is missing fails, and the run goes on.
    args.emplace_back("--only");
    args.emplace_back("1092771.LOFI");
    const auto missing = run_eval(scratch.path(), args);
    CAPTURE(missing.out, missing.err);
    CHECK(missing.status == 1);
    CHECK(missing.err.starts_with("failed 1092771.LOFI: "));
    CHECK(missing.out.find("tracks 4\n") != std::string::npos);
    CHECK(missing.out.find("track 1092771.LOFI 136.00 none none 0 0\n") != std::string::npos);
}

} // namespace
} // namespace ks::bpm_evaluation
