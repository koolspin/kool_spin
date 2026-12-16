// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-storage/spec.md: a run killed at any
// moment leaves the library and the cache consistent, and the next carries
// on (requirements 8, 18, and 19); and, on the reference machines, a run with
// nothing to do over 10,000 tracks takes under 2 s (requirement 11). The
// helper program (storage_helper.cpp) scans and analyzes with the fakes.

#include <ks/library/analyses.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/database.h>
#include <ks/library/files.h>

#include "hardware.h"
#include "storage_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using namespace ks::analysis_storage::test;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::Process;
using ks::library_core::test::query_int;
using ks::library_core::test::query_text;
using ks::library_core::test::RunOptions;
namespace library = ks::library;

/// The random numbers' seed, shown with any failure.
std::uint32_t seed() {
    static const std::uint32_t kSeed = std::random_device{}();
    return kSeed;
}

/// How many kills must land while the helper is analyzing, and how many
/// attempts may be made to land them.
constexpr int kKills = 20;
constexpr int kAttempts = 60;

/// How many unkilled runs time the analyzing.
constexpr int kTimings = 3;

/// The helper, running with `args`.
class Helper : public Process {
public:
    Helper(const fs::path& scratch, const std::vector<std::string>& args)
        : Process{scratch, kStorageHelperPath, args} {}
};

/// The last "<prefix><n>" line's n, or nothing.
std::optional<std::size_t> last_number(const std::string& out, std::string_view prefix) {
    std::optional<std::size_t> last;
    for (const std::string& line : lines_of(out)) {
        if (line.starts_with(prefix)) {
            last = std::stoull(line.substr(prefix.size()));
        }
    }
    return last;
}

/// `count` scripts in `music`, in folders of `per_folder`, each its own
/// audio.
void write_scripts(const fs::path& music, std::size_t count, std::size_t per_folder) {
    for (std::size_t i = 0; i < count; ++i) {
        const fs::path folder = music / std::format("folder{:03}", i / per_folder);
        Script script;
        script.audio = std::format("audio {}", i);
        script.tags.front() = std::format("title {}", i);
        write_script(folder / std::format("file{:05}.mp3", i), script);
    }
}

/// Scans `music` into the library in `library` with the helper, to the end.
void helper_scan(const fs::path& scratch, const fs::path& library, const fs::path& music) {
    Helper helper{scratch, {"scan", library.string(), music.string()}};
    const int status = helper.wait(std::chrono::minutes{5}).value_or(-1);
    CAPTURE(helper.err());
    REQUIRE(status == 0);
    REQUIRE(helper.printed("whole", 0ms));
}

/// Analyzes the library in `library` with the helper, to the end, and checks
/// that it was whole. How many tracks it asked for.
std::size_t helper_analyze(const fs::path& scratch, const fs::path& library,
                           const fs::path& cache) {
    Helper helper{scratch, {"analyze", library.string(), cache.string()}};
    const int status = helper.wait(std::chrono::minutes{5}).value_or(-1);
    CAPTURE(helper.err(), helper.out());
    REQUIRE(status == 0);
    CHECK(helper.printed("whole", 0ms));
    return last_number(helper.out(), "asked ").value_or(0);
}

/// Analyzes a scanned library with the helper, to the end. How long it took
/// from printing "analyzing" to ending.
std::chrono::microseconds timed_analyze(const fs::path& scratch, const fs::path& library,
                                        const fs::path& cache) {
    Helper helper{scratch, {"analyze", library.string(), cache.string()}};
    REQUIRE(helper.printed("analyzing", 60s));
    const auto begin = std::chrono::steady_clock::now();
    const int status = helper.wait(std::chrono::minutes{5}).value_or(-1);
    const auto took = std::chrono::steady_clock::now() - begin;
    CAPTURE(helper.err());
    REQUIRE(status == 0);
    CHECK(helper.printed("whole", 0ms));
    return std::chrono::duration_cast<std::chrono::microseconds>(took);
}

/// Every result in the library in `library` whose cache file, in `cache`,
/// doesn't match it, by track ID.
std::vector<std::int64_t> uncached(const fs::path& library, const fs::path& cache) {
    const std::expected<library::Database, library::OpenFailure> db =
        library::open_reader(library, true);
    REQUIRE(db.has_value());
    const std::expected<library::Listing, std::string> listing = library::list_files(*db);
    REQUIRE(listing.has_value());
    const std::expected<std::vector<library::StoredAnalysis>, std::string> all =
        library::list_analyses(*db);
    REQUIRE(all.has_value());
    std::vector<std::int64_t> bad;
    for (const library::StoredAnalysis& stored : *all) {
        if (stored.refused) {
            continue;
        }
        const library::Track track = ks::scanner::test::track_with(*listing, stored.track_id);
        if (!library::check_cache_file(cache, header_for(track, stored))) {
            bad.push_back(stored.track_id);
        }
    }
    return bad;
}

/// Runs `ks-library analyze` on `lib`'s library and cache, where it can't
/// reach any kool_spin.
Finished run_analyze(const Storage& lib) {
    return ks::library_core::test::run_library(lib.scratch(), lib.library(),
                                               {"--runtime-dir", (lib.dir() / "nowhere").string(),
                                                "--cache-dir", lib.cache().string(), "analyze"},
                                               RunOptions{.cwd = lib.dir(), .env = {}});
}

} // namespace

TEST_CASE("Analysis storage: killed mid-run", "[analysis-storage]") {
    const Storage lib;
    const fs::path music = lib.dir() / "music";
    constexpr std::size_t kTracks = 2'000;
    write_scripts(music, kTracks, 100);
    std::mt19937 random{seed()};
    CAPTURE(seed());

    // How long analyzing takes, unkilled.
    auto window = std::chrono::microseconds::max();
    for (int run = 0; run < kTimings; ++run) {
        CAPTURE(run);
        const fs::path timing = lib.dir() / std::format("timing-{}", run);
        helper_scan(lib.scratch(), timing, music);
        window = std::min(window, timed_analyze(lib.scratch(), timing, timing / "cache"));
    }

    int during = 0;
    for (int attempt = 0; attempt < kAttempts && during < kKills; ++attempt) {
        CAPTURE(attempt);
        const fs::path library = lib.dir() / std::format("library-{}", attempt);
        const fs::path cache = library / "cache";
        helper_scan(lib.scratch(), library, music);
        std::size_t reported = 0;
        {
            Helper helper{lib.scratch(), {"analyze", library.string(), cache.string()}};
            REQUIRE(helper.printed("analyzing", 60s));
            std::uniform_int_distribution<std::int64_t> pick{0, window.count()};
            const std::chrono::microseconds delay{pick(random)};
            std::this_thread::sleep_for(delay);
            const int status = helper.kill().value_or(-1);
            CAPTURE(helper.err());
            REQUIRE((status == 0 || status == 128 + SIGKILL));
            if (status == 0) {
                // It ended first: later kills come sooner.
                window = delay;
            } else {
                ++during;
            }
            reported = last_number(helper.out(), "batch ").value_or(0);
        }

        // Opened read-write, so that SQLite recovers what the run left.
        const fs::path file = library / "library.db";
        CHECK(query_text(file, "PRAGMA integrity_check") == "ok");
        const std::int64_t stored = query_int(file, "SELECT count(*) FROM analyses");
        CHECK(stored >= static_cast<std::int64_t>(reported));
        CHECK(uncached(library, cache).empty());

        // The next run asks only for the tracks without an analysis, and
        // ends whole, with one for each track.
        const std::size_t asked = helper_analyze(lib.scratch(), library, cache);
        CHECK(static_cast<std::int64_t>(asked) == static_cast<std::int64_t>(kTracks) - stored);
        CHECK(query_int(file, "SELECT count(*) FROM analyses") ==
              static_cast<std::int64_t>(kTracks));
        CHECK(query_int(file, "SELECT count(*) FROM analyses WHERE refused IS NOT NULL") == 0);
        CHECK(uncached(library, cache).empty());
    }
    CAPTURE(window.count());
    CHECK(during == kKills);
}

TEST_CASE("Analysis storage: timing a run with nothing to do", "[analysis-storage][hardware]") {
    ks::test::hardware_test_only();
    const Storage lib;
    const fs::path music = lib.dir() / "music";
    constexpr std::size_t kTracks = 10'000;
    write_scripts(music, kTracks, 100);
    helper_scan(lib.scratch(), lib.library(), music);
    REQUIRE(helper_analyze(lib.scratch(), lib.library(), lib.cache()) == kTracks);

    // Once to warm the cache, then timed.
    const Finished warm = run_analyze(lib);
    CAPTURE(warm.err);
    REQUIRE(warm.status == 0);
    const auto begin = std::chrono::steady_clock::now();
    const Finished timed = run_analyze(lib);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - begin;
    CAPTURE(timed.err);
    REQUIRE(timed.status == 0);
    CHECK(timed.out == line_for(counts(kTracks, 0, 0, 0, 0, kTracks)) + "\n");

    constexpr double kLimit = 2.0;
    ks::test::report_measurement("analyze with nothing to do, 10,000 tracks", took.count(), "s",
                                 kLimit);
    CHECK(took.count() < kLimit);
}
