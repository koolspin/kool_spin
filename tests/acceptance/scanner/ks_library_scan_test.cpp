// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/scanner/spec.md: `ks-library scan` against
// kool_spin (requirements 15, 16, 23, 25 to 27): real files read by the real
// worker, a worker that crashes, and kool_spin missing or killed. These start
// kool_spin, so the build loop's sandbox blocks them (CLAUDE.md).

#include <ks/decode/identity.h>
#include <ks/ipc/messages.h>
#include <ks/library/files.h>
#include <ks/tags/tags.h>

#include "jobs_support.h"
#include "library_support.h"
#include "read_support.h"
#include "scanner_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::make_folder;
using ks::library_core::test::RunOptions;
using ks::library_jobs::test::kFakeLibraryWorkerPath;
using ks::library_jobs::test::Session;
using ks::track_loading::test::kWorkerPath;
using namespace std::chrono_literals;

/// Runs `ks-library --library-dir <library> --runtime-dir <runtime> <args>`.
Finished run_library(const fs::path& scratch, const fs::path& library, const fs::path& runtime,
                     const std::vector<std::string>& args) {
    std::vector<std::string> all{"--runtime-dir", runtime.string()};
    all.insert(all.end(), args.begin(), args.end());
    return ks::library_core::test::run_library(scratch, library, all,
                                               RunOptions{.cwd = scratch, .env = {}});
}

/// The arguments of `ks-library --library-dir <library> --runtime-dir
/// <runtime> scan`.
std::vector<std::string> scan_args(const fs::path& library, const fs::path& runtime) {
    return {"--library-dir", library.string(), "--runtime-dir", runtime.string(), "scan"};
}

/// The line for `music` with these counts.
std::string line_for(const fs::path& music, const ks::library::FolderCounts& c) {
    return std::format("{}: {} found, {} new, {} moved, {} changed, {} unchanged, {} refused, "
                       "{} unavailable, {} missing, {} skipped",
                       music.string(), c.found, c.added, c.moved, c.changed, c.unchanged, c.refused,
                       c.unavailable, c.missing, c.skipped);
}

/// True if every line of `err` is a progress line.
bool only_progress(const std::string& err) {
    return std::ranges::all_of(lines_of(err), [](const std::string& line) {
        return line.starts_with("ks-library: read ");
    });
}

/// How many lines of `err` are about kool_spin, other than the files'
/// own lines.
std::size_t kool_spin_lines(const std::string& err) {
    return static_cast<std::size_t>(std::ranges::count_if(lines_of(err), [](const std::string& l) {
        return l.starts_with("ks-library: ") && l.contains("kool_spin") &&
               !l.contains("unavailable: ");
    }));
}

/// A script for ks_fake_library_worker (fake_library_worker.cpp), which
/// writes `started` once its worker has the job.
std::string fake_job(const fs::path& started, const std::string& end,
                     const std::optional<fs::path>& wait = std::nullopt) {
    std::string text = "ks-fake-read\nstarted " + started.string() + "\n";
    if (wait) {
        text += "wait " + wait->string() + "\n";
    }
    return text + "end " + end + "\n";
}

std::string hex(const std::array<std::uint8_t, 16>& bytes) {
    std::string text;
    for (const std::uint8_t byte : bytes) {
        text += std::format("{:02x}", byte);
    }
    return text;
}

} // namespace

TEST_CASE("ks-library scan: real files", "[ks-library][scanner]") {
    const Session session{kWorkerPath};
    const fs::path music = fs::canonical(session.dir()) / "music";
    const fs::path library = session.dir() / "library";
    make_folder(music);
    int round = 0;
    for (const ks::read_job::test::Fixture& fixture : ks::read_job::test::kFixtures) {
        const fs::path path = ks::read_job::test::copy_fixture(music, fixture.name);
        ks::read_job::test::tag_file(path, ks::read_job::test::distinct_tags(round));
        ++round;
    }
    const std::size_t count = ks::read_job::test::kFixtures.size();
    REQUIRE(ks::library_core::test::run_library(session.dir(), library,
                                                {"folder", "add", music.string()})
                .status == 0);

    const Finished first = run_library(session.dir(), library, session.dir(), {"scan"});
    CAPTURE(first.err);
    CHECK(first.status == 0);
    CHECK(first.out ==
          line_for(music, ks::scanner::test::counts(count, count, 0, 0, 0, 0, 0, 0, 0)) + "\n");
    CHECK(only_progress(first.err));

    // Each row holds what `ks-library read` prints for its file.
    const std::expected<ks::library::Database, ks::library::OpenFailure> db =
        ks::library::open_reader(library, true);
    REQUIRE(db.has_value());
    const std::expected<ks::library::Listing, std::string> listing = ks::library::list_files(*db);
    REQUIRE(listing.has_value());
    CHECK(listing->files.size() == count);
    for (const ks::read_job::test::Fixture& fixture : ks::read_job::test::kFixtures) {
        const std::string name{fixture.name};
        CAPTURE(name);
        const fs::path path = music / name;
        const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);
        const ks::tags::Tags tags =
            ks::read_job::test::tags_of(path, identity.container, identity.codec);
        const ks::library::File file = ks::scanner::test::file_at(*listing, music, name);
        for (std::size_t i = 0; i < ks::ipc::kTagFieldCount; ++i) {
            CAPTURE(i);
            CHECK(std::span{file.tags}[i] ==
                  ks::tags::field(tags, static_cast<ks::ipc::TagField>(i)));
        }
        const ks::library::Track track = ks::scanner::test::track_of(*listing, music, name);
        CHECK(hex(track.hash) ==
              std::format("{:016x}{:016x}", identity.hash.high, identity.hash.low));
        CHECK(track.hash_version == ks::decode::kAudioHashVersion);
        CHECK(track.codec == identity.codec);
        CHECK(track.sample_rate == identity.sample_rate);
        CHECK(track.channels == identity.channels);
        CHECK(track.frames == identity.frames);
    }

    // A second scan reads nothing, so it needs no kool_spin: no worker starts.
    const Finished second =
        run_library(session.dir(), library, session.dir() / "nowhere", {"scan"});
    CAPTURE(second.err);
    CHECK(second.status == 0);
    CHECK(second.out ==
          line_for(music, ks::scanner::test::counts(count, 0, 0, 0, count, 0, 0, 0, 0)) + "\n");
}

TEST_CASE("ks-library scan: a worker crash flags its file", "[ks-library][scanner]") {
    const Session session{kFakeLibraryWorkerPath};
    const fs::path music = fs::canonical(session.dir()) / "music";
    const fs::path library = session.dir() / "library";
    make_folder(music);
    std::vector<fs::path> started;
    for (int i = 0; i < 5; ++i) {
        started.push_back(session.dir() / std::format("f{}.started", i));
        ks::library_core::test::write_file(
            music / std::format("f{}.mp3", i),
            fake_job(started.back(), i == 2 ? "crash" : std::format("read f{}", i)));
    }
    REQUIRE(ks::library_core::test::run_library(session.dir(), library,
                                                {"folder", "add", music.string()})
                .status == 0);

    const Finished first = run_library(session.dir(), library, session.dir(), {"scan"});
    CAPTURE(first.err);
    CHECK(first.status == 0);
    CHECK(first.out ==
          line_for(music, ks::scanner::test::counts(5, 4, 0, 0, 0, 1, 0, 0, 0)) + "\n");
    CHECK(std::ranges::count_if(lines_of(first.err), [&](const std::string& line) {
              return line.starts_with("ks-library: warning: ") &&
                     line.contains((music / "f2.mp3").string()) && line.contains("refused: ") &&
                     line.contains("signal 11");
          }) == 1);
    {
        const auto db = ks::library::open_reader(library, true);
        REQUIRE(db.has_value());
        const auto listing = ks::library::list_files(*db);
        REQUIRE(listing.has_value());
        const ks::library::File crashed = ks::scanner::test::file_at(*listing, music, "f2.mp3");
        CHECK(crashed.refused.value_or("").contains("signal 11"));
        CHECK_FALSE(crashed.track_id.has_value());
        for (const int i : {0, 1, 3, 4}) {
            CHECK(ks::scanner::test::file_at(*listing, music, std::format("f{}.mp3", i))
                      .tags.front() == std::format("f{}", i));
        }
    }

    // Flagged: not asked for again.
    fs::remove(started[2]);
    const Finished second = run_library(session.dir(), library, session.dir(), {"scan"});
    CHECK(second.status == 0);
    CHECK(second.out ==
          line_for(music, ks::scanner::test::counts(5, 0, 0, 0, 5, 0, 0, 0, 0)) + "\n");
    CHECK_FALSE(fs::exists(started[2]));

    // Rewritten to be read, it's read, and the flag goes.
    ks::library_core::test::write_file(music / "f2.mp3", fake_job(started[2], "read f2"));
    const Finished third = run_library(session.dir(), library, session.dir(), {"scan"});
    CAPTURE(third.err);
    CHECK(third.status == 0);
    CHECK(third.out ==
          line_for(music, ks::scanner::test::counts(5, 0, 0, 1, 4, 0, 0, 0, 0)) + "\n");
    const auto db = ks::library::open_reader(library, true);
    REQUIRE(db.has_value());
    const auto listing = ks::library::list_files(*db);
    REQUIRE(listing.has_value());
    const ks::library::File fixed = ks::scanner::test::file_at(*listing, music, "f2.mp3");
    CHECK_FALSE(fixed.refused.has_value());
    CHECK(fixed.tags.front() == "f2");
}

TEST_CASE("ks-library scan: without kool_spin", "[ks-library][scanner]") {
    SECTION("no kool_spin") {
        ks::scanner::test::Library lib;
        const fs::path music = lib.add_folder("music");
        ks::scanner::test::write_script(music / "old.mp3",
                                        ks::scanner::test::tagged("old", "audio old"));
        static_cast<void>(lib.scan(ks::scanner::test::kT1));
        fs::remove(music / "old.mp3");
        ks::scanner::test::write_script(music / "new1.mp3",
                                        ks::scanner::test::tagged("new1", "audio new1"));
        ks::scanner::test::write_script(music / "new2.mp3",
                                        ks::scanner::test::tagged("new2", "audio new2"));

        const Finished scan =
            run_library(lib.scratch(), lib.library(), lib.dir() / "nowhere", {"scan"});
        CAPTURE(scan.err);
        CHECK(scan.status == 1);
        CHECK(scan.out ==
              line_for(music, ks::scanner::test::counts(2, 0, 0, 0, 0, 0, 2, 1, 0)) + "\n");
        CHECK(kool_spin_lines(scan.err) == 1);
        const ks::library::Listing listing = lib.listing();
        CHECK_FALSE(ks::scanner::test::find_file(listing, music, "new1.mp3").has_value());
        CHECK_FALSE(ks::scanner::test::find_file(listing, music, "new2.mp3").has_value());
        CHECK(ks::scanner::test::file_at(listing, music, "old.mp3").missing_since.has_value());
    }

    SECTION("kool_spin killed while a job is held") {
        Session session{kFakeLibraryWorkerPath, {"--library-workers", "1"}};
        const fs::path music = fs::canonical(session.dir()) / "music";
        const fs::path library = session.dir() / "library";
        make_folder(music);
        for (int i = 0; i < 3; ++i) {
            ks::library_core::test::write_file(
                music / std::format("a{}.mp3", i),
                fake_job(session.dir() / std::format("a{}.started", i),
                         std::format("read a{}", i)));
        }
        const fs::path held = session.dir() / "z.started";
        ks::library_core::test::write_file(music / "z.mp3",
                                           fake_job(held, "read z", session.dir() / "z.go"));
        REQUIRE(ks::library_core::test::run_library(session.dir(), library,
                                                    {"folder", "add", music.string()})
                    .status == 0);

        ks::library_core::test::Process scan{session.dir(), ks::library_core::test::kLibraryPath,
                                             scan_args(library, session.dir()),
                                             RunOptions{.cwd = session.dir(), .env = {}}};
        // One worker, so the files before it have been answered.
        REQUIRE(ks::scanner::test::eventually(
            [&] { return fs::exists(held) || scan.wait(0ms).has_value(); }, 30s));
        CAPTURE(scan.err());
        REQUIRE(fs::exists(held));
        session.process().signal(SIGKILL);
        CHECK(scan.wait(20s) == 1);
        CAPTURE(scan.err());
        CHECK(kool_spin_lines(scan.err()) == 1);

        const auto db = ks::library::open_reader(library, true);
        REQUIRE(db.has_value());
        const auto listing = ks::library::list_files(*db);
        REQUIRE(listing.has_value());
        for (int i = 0; i < 3; ++i) {
            CHECK(ks::scanner::test::file_at(*listing, music, std::format("a{}.mp3", i))
                      .tags.front() == std::format("a{}", i));
        }
        CHECK_FALSE(ks::scanner::test::find_file(*listing, music, "z.mp3").has_value());
    }
}
