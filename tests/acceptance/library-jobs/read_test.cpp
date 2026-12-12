// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-jobs/spec.md: ks-library read
// (requirements 17 to 21), against kool_spin.

#include <ks/decode/identity.h>
#include <ks/ipc/messages.h>
#include <ks/tags/tags.h>

#include "jobs_support.h"
#include "library_support.h"
#include "read_support.h"
#include "tracks_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::RunOptions;
using ks::library_jobs::test::FakeJob;
using ks::library_jobs::test::held_jobs;
using ks::library_jobs::test::kFakeLibraryWorkerPath;
using ks::library_jobs::test::make_job;
using ks::library_jobs::test::Session;
using ks::track_loading::test::kWorkerPath;

/// What requirement 19 calls each tag, in TagField's order.
constexpr std::array<std::string_view, ks::ipc::kTagFieldCount> kNames{
    "title",   "artist", "album",    "album artist", "genre",        "comment", "composer",
    "remixer", "label",  "grouping", "year",         "track number", "bpm",     "key",
};

/// `text` with its control characters as `\xNN`.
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

/// What ks-library read prints for the file at `path`, given as `given`
/// (requirement 19), from what read_identity() and read_tags() find in this
/// process.
std::string expected_output(const fs::path& path, const std::string& given) {
    const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);
    const ks::tags::Tags tags =
        ks::read_job::test::tags_of(path, identity.container, identity.codec);
    const std::uint64_t ms =
        ((identity.frames * 1'000) + (identity.sample_rate / 2)) / identity.sample_rate;
    std::string out = std::format(
        "{}\n  hash: {:016x}{:016x}\n  audio: {}, {} Hz, {} {}, {} frames ({}:{:02}.{:03})\n",
        escaped(given), identity.hash.high, identity.hash.low, identity.codec, identity.sample_rate,
        identity.channels, identity.channels == 1 ? "channel" : "channels", identity.frames,
        ms / 60'000, (ms / 1'000) % 60, ms % 1'000);
    std::size_t index = 0;
    for (const std::string_view name : kNames) {
        const std::string& value = ks::tags::field(tags, static_cast<ks::ipc::TagField>(index));
        if (!value.empty()) {
            out += std::format("  {}: {}\n", name, escaped(value));
        }
        ++index;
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

/// The arguments of `ks-library --runtime-dir <dir> read <files>...`.
std::vector<std::string> read_args(const fs::path& dir, const std::vector<std::string>& files) {
    std::vector<std::string> args{"--runtime-dir", dir.string(), "read"};
    args.insert(args.end(), files.begin(), files.end());
    return args;
}

/// Runs ks-library read on `files`, against `session`.
Finished run_read(const Session& session, const std::vector<std::string>& files) {
    return ks::library_core::test::run_library(session.dir(), read_args(session.dir(), files),
                                               at_home(session));
}

/// True if `text` is one `ks-library: ` line that names kool_spin.
bool one_line_about_kool_spin(const std::string& text) {
    const std::vector<std::string> lines = lines_of(text);
    return lines.size() == 1 && lines.front().starts_with("ks-library: ") &&
           lines.front().contains("kool_spin");
}

} // namespace

TEST_CASE("ks-library read: tags facts and hash", "[ks-library][library-jobs]") {
    const Session session{kWorkerPath};
    std::vector<std::string> files;
    std::string expected;
    int round = 0;
    for (const ks::read_job::test::Fixture& fixture : ks::read_job::test::kFixtures) {
        const fs::path path = ks::read_job::test::copy_fixture(session.dir(), fixture.name);
        ks::read_job::test::tag_file(path, ks::read_job::test::distinct_tags(round));
        ++round;
        files.push_back(path.string());
        expected += expected_output(path, files.back());
    }
    // Untagged, and given relative to the working directory.
    const fs::path plain =
        ks::read_job::test::copy_fixture(session.dir(), "tone.flac", "plain.flac");
    files.emplace_back("plain.flac");
    expected += expected_output(plain, files.back());
    // A value of two lines is printed as one.
    const fs::path two_lines =
        ks::read_job::test::copy_fixture(session.dir(), "tone.flac", "lines.flac");
    ks::tags::Tags tags;
    tags.title = "two\nlines";
    ks::read_job::test::tag_file(two_lines, tags);
    files.push_back(two_lines.string());
    expected += expected_output(two_lines, files.back());
#ifdef __linux__
    // A name that isn't UTF-8. macOS's file systems refuse one.
    const fs::path latin1 =
        ks::read_job::test::copy_fixture(session.dir(), "tone.flac", "caf\xE9.flac");
    files.push_back(latin1.string());
    expected += expected_output(latin1, files.back());
#endif

    const Finished read = run_read(session, files);
    CHECK(read.out == expected);
    CHECK(read.err.empty());
    CHECK(read.status == 0);
    CHECK(read.out.contains("  title: two\\x0Alines\n"));
    CHECK_FALSE(fs::exists(session.dir() / "home"));
    CHECK_FALSE(fs::exists(session.dir() / "data"));
}

TEST_CASE("ks-library read: many files", "[ks-library][library-jobs]") {
    const Session session{kFakeLibraryWorkerPath, {"--library-workers", "4"}};
    std::vector<std::string> files;
    std::vector<std::string> titles;
    for (int i = 0; i < 100; ++i) {
        const std::string name = std::format("file{}", i);
        files.push_back(make_job(session.dir(), name, {.end = "read " + name}).file.string());
        titles.push_back("  title: " + name);
    }
    const Finished read = run_read(session, files);
    CAPTURE(read.err);
    CHECK(read.status == 0);
    std::vector<std::string> paths_printed;
    std::vector<std::string> titles_printed;
    for (const std::string& line : lines_of(read.out)) {
        if (line.starts_with("  title: ")) {
            titles_printed.push_back(line);
        } else if (!line.starts_with("  ")) {
            paths_printed.push_back(line);
        }
    }
    CHECK(paths_printed == files);
    CHECK(titles_printed == titles);
}

TEST_CASE("ks-library read: failures", "[ks-library][library-jobs]") {
    SECTION("files that can't be read") {
        const Session session{kWorkerPath};
        const std::string first =
            ks::read_job::test::copy_fixture(session.dir(), "tone.flac").string();
        const std::string last =
            ks::read_job::test::copy_fixture(session.dir(), "tone.mp3").string();
        const std::string missing = (session.dir() / "missing.flac").string();
        const std::string directory = (session.dir() / "directory").string();
        REQUIRE(fs::create_directory(directory));
        const std::string fifo = (session.dir() / "fifo").string();
        REQUIRE(::mkfifo(fifo.c_str(), 0600) == 0);
        const std::string text = (session.dir() / "notes.txt").string();
        ks::logs::test::write_file(text, "not music\n");

        const Finished read = run_read(session, {first, missing, directory, fifo, text, last});
        CHECK(read.status == 1);
        CHECK(read.out == expected_output(first, first) + expected_output(last, last));
        const std::vector<std::string> lines = lines_of(read.err);
        CAPTURE(read.err);
        CHECK(lines.size() == 4);
        for (const std::string& path : {missing, directory, fifo, text}) {
            CAPTURE(path);
            CHECK(std::ranges::count_if(lines, [&](const std::string& line) {
                      const std::string start = "ks-library: " + path + ": ";
                      return line.starts_with(start) && line.size() > start.size();
                  }) == 1);
        }
    }

    SECTION("no kool_spin") {
        const ks::library_core::test::TempDir dir;
        const Finished read = ks::library_core::test::run_library(
            dir.path(),
            read_args(dir.path() / "nowhere", {ks::read_job::test::fixture("tone.flac").string()}));
        CHECK(read.status == 1);
        CHECK(read.out.empty());
        CAPTURE(read.err);
        CHECK(one_line_about_kool_spin(read.err));
    }

    SECTION("kool_spin dies, or stops answering") {
        Session session{kFakeLibraryWorkerPath};
        const FakeJob job = held_jobs(session.dir(), "job", 1).front();
        ks::library_core::test::Process run{session.dir(), ks::library_core::test::kLibraryPath,
                                            read_args(session.dir(), {job.file.string()}),
                                            at_home(session)};
        REQUIRE(job.starts());
        SECTION("it dies") {
            session.process().signal(SIGKILL);
            CHECK(run.wait(std::chrono::seconds{10}) == 1);
        }
        SECTION("it stops answering") {
            session.process().signal(SIGSTOP);
            CHECK(run.wait(std::chrono::seconds{20}) == 1);
        }
        CAPTURE(run.err());
        CHECK(run.out().empty());
        CHECK(one_line_about_kool_spin(run.err()));
    }
}

TEST_CASE("ks-library read: usage", "[ks-library][library-jobs]") {
    const ks::library_core::test::TempDir dir;
    const std::string run = (dir.path() / "run").string();
    const std::string library = (dir.path() / "library").string();
    const std::string file = ks::read_job::test::fixture("tone.flac").string();
    for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
             {"read"},
             {"--runtime-dir", run, "read"},
             {"read", ""},
             {"read", file, ""},
             {"read", file, "--long"},
             {"read", file, "--runtime-dir"},
             {"--runtime-dir", "", "read", file},
             {"--runtime-dir", run, "--runtime-dir", run, "read", file},
             {"--library-dir", library, "read", file},
             {"read", file, "--library-dir"},
             {"--runtime-dir", run, "folder", "list"},
             {"--runtime-dir", run, "--library-dir", library, "folder", "list"},
         }) {
        CAPTURE(bad);
        const Finished read = ks::library_core::test::run_library(dir.path(), bad);
        CHECK(read.status == 2);
        CHECK(read.out.empty());
        CHECK(lines_of(read.err).size() == 1);
        CHECK(read.err.starts_with("ks-library: "));
    }
    // The same command line without a mistake isn't a usage error: it finds no
    // kool_spin.
    CHECK(ks::library_core::test::run_library(dir.path(), {"--runtime-dir", run, "read", file})
              .status == 1);
    CHECK_FALSE(fs::exists(library));
}
