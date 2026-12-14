// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/scanner/spec.md: a scan killed at any moment
// leaves the library consistent, and the next carries on (requirement 24);
// and a rescan of 10,000 unchanged files opens none of them (requirements 11
// and 23), and, on the reference machines, takes under 2 s. The helper
// program (scanner_helper.cpp) scans, or writes rows directly.

#include <ks/library/files.h>

#include "hardware.h"
#include "scanner_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ks::scanner::test;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::Process;
using ks::library_core::test::query_int;
using ks::library_core::test::query_text;
using ks::library_core::test::RunOptions;

/// The random numbers' seed, shown with any failure.
std::uint32_t seed() {
    static const std::uint32_t kSeed = std::random_device{}();
    return kSeed;
}

/// How many kills must land while the helper is reading, and how many
/// attempts may be made to land them.
constexpr int kKills = 20;
constexpr int kAttempts = 60;

/// How many unkilled runs time the reading.
constexpr int kTimings = 3;

/// The helper, running with `args`.
class Helper : public Process {
public:
    Helper(const fs::path& scratch, const std::vector<std::string>& args)
        : Process{scratch, kScannerHelperPath, args} {}
};

/// The last "batch <n>" line's n, or 0.
std::size_t last_batch(const std::string& out) {
    std::size_t last = 0;
    for (const std::string& line : lines_of(out)) {
        if (line.starts_with("batch ")) {
            last = std::max<std::size_t>(last, std::stoull(line.substr(6)));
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

/// The line ks-library prints for a rescan of `count` unchanged files in
/// `music`.
std::string unchanged_line(const fs::path& music, std::size_t count) {
    return std::format("{}: {} found, 0 new, 0 moved, 0 changed, {} unchanged, 0 refused, "
                       "0 unavailable, 0 missing, 0 skipped",
                       music.string(), count, count);
}

/// Runs the helper's `scan` to the end, and checks that it was whole.
void full_scan(const fs::path& scratch, const fs::path& library, const fs::path& music) {
    Helper helper{scratch, {"scan", library.string(), music.string()}};
    const int status = helper.wait(std::chrono::minutes{5}).value_or(-1);
    CAPTURE(helper.err());
    REQUIRE(status == 0);
    CHECK(helper.printed("whole", 0ms));
}

/// Runs the helper's `scan` of a new library to the end, and checks that it
/// was whole. How long it took from printing "reading" to ending.
std::chrono::microseconds timed_scan(const fs::path& scratch, const fs::path& library,
                                     const fs::path& music) {
    Helper helper{scratch, {"scan", library.string(), music.string()}};
    REQUIRE(helper.printed("reading", 60s));
    const auto begin = std::chrono::steady_clock::now();
    const int status = helper.wait(std::chrono::minutes{5}).value_or(-1);
    const auto took = std::chrono::steady_clock::now() - begin;
    CAPTURE(helper.err());
    REQUIRE(status == 0);
    CHECK(helper.printed("whole", 0ms));
    return std::chrono::duration_cast<std::chrono::microseconds>(took);
}

/// Runs `ks-library --library-dir <library> --runtime-dir <nowhere> scan`, so
/// it can't reach any kool_spin.
Finished rescan(const Library& lib) {
    return ks::library_core::test::run_library(
        lib.scratch(), lib.library(), {"--runtime-dir", (lib.dir() / "nowhere").string(), "scan"},
        RunOptions{.cwd = lib.dir(), .env = {}});
}

} // namespace

TEST_CASE("Scanner: killed mid-scan", "[scanner]") {
    const Library lib;
    const fs::path music = lib.dir() / "music";
    constexpr std::size_t kFiles = 2'000;
    write_scripts(music, kFiles, 100);
    std::mt19937 random{seed()};
    CAPTURE(seed());

    // How long reading takes, unkilled.
    auto window = std::chrono::microseconds::max();
    for (int run = 0; run < kTimings; ++run) {
        CAPTURE(run);
        const fs::path timing = lib.dir() / std::format("timing-{}", run);
        window = std::min(window, timed_scan(lib.scratch(), timing, music));
    }

    int during = 0;
    for (int attempt = 0; attempt < kAttempts && during < kKills; ++attempt) {
        CAPTURE(attempt);
        const fs::path library = lib.dir() / std::format("library-{}", attempt);
        std::size_t reported = 0;
        {
            Helper helper{lib.scratch(), {"scan", library.string(), music.string()}};
            REQUIRE(helper.printed("reading", 60s));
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
            reported = last_batch(helper.out());
        }

        // Opened read-write, so that SQLite recovers what the scan left.
        const fs::path file = library / "library.db";
        CHECK(query_text(file, "PRAGMA integrity_check") == "ok");
        CHECK(query_int(file, "SELECT count(*) FROM files WHERE (track_id IS NULL) = "
                              "(refused IS NULL)") == 0);
        CHECK(query_int(file, "SELECT count(*) FROM files") >= static_cast<std::int64_t>(reported));

        // The next scan carries on, and ends whole, with each file once.
        full_scan(lib.scratch(), library, music);
        CHECK(query_int(file, "SELECT count(*) FROM files") == static_cast<std::int64_t>(kFiles));
        CHECK(query_int(file, "SELECT count(DISTINCT path) FROM files") ==
              static_cast<std::int64_t>(kFiles));
        CHECK(query_int(file, "SELECT count(*) FROM files WHERE missing_since IS NOT NULL") == 0);
    }
    CAPTURE(window.count());
    CHECK(during == kKills);
}

TEST_CASE("Scanner: a rescan of 10,000 unchanged files", "[scanner]") {
    ks::library_core::test::skip_as_root();
    const Library lib;
    const fs::path music = lib.dir() / "music";
    constexpr std::size_t kFiles = 10'000;
    write_scripts(music, kFiles, 100);
    // Unreadable: opening any of them would fail.
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{music}) {
        if (entry.is_regular_file()) {
            fs::permissions(entry.path(), fs::perms::none);
        }
    }
    // The rows, written directly, with each file's status after the chmod.
    {
        Helper helper{lib.scratch(), {"seed", lib.library().string(), music.string()}};
        REQUIRE(helper.wait(std::chrono::minutes{5}) == 0);
        REQUIRE(helper.printed(std::format("seeded {}", kFiles), 0ms));
    }

    Process scan{lib.scratch(),
                 ks::library_core::test::kLibraryPath,
                 {"--library-dir", lib.library().string(), "--runtime-dir",
                  (lib.dir() / "nowhere").string(), "scan"},
                 RunOptions{.cwd = lib.dir(), .env = {}}};
    // A deadline that only catches a hang.
    const std::optional<int> status = scan.wait(60s);
    CAPTURE(scan.err());
    REQUIRE(status.has_value());
    CHECK(status == 0);
    CHECK(scan.out() == unchanged_line(music, kFiles) + "\n");
    CHECK(scan.err().empty());
}

TEST_CASE("Scanner: timing a rescan of 10,000 unchanged files", "[scanner][hardware]") {
    ks::test::hardware_test_only();
    const Library lib;
    const fs::path music = lib.dir() / "music";
    constexpr std::size_t kFiles = 10'000;
    write_scripts(music, kFiles, 100);
    full_scan(lib.scratch(), lib.library(), music);

    // Once to warm the cache, then timed.
    const Finished warm = rescan(lib);
    CAPTURE(warm.err);
    REQUIRE(warm.status == 0);
    const auto begin = std::chrono::steady_clock::now();
    const Finished timed = rescan(lib);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - begin;
    CAPTURE(timed.err);
    REQUIRE(timed.status == 0);
    CHECK(timed.out == unchanged_line(music, kFiles) + "\n");

    constexpr double kLimit = 2.0;
    ks::test::report_measurement("rescan of 10,000 unchanged files", took.count(), "s", kLimit);
    CHECK(took.count() < kLimit);
}
