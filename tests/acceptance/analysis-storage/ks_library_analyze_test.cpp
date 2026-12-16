// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-storage/spec.md: `ks-library analyze`
// against kool_spin (requirements 13, 16, 17, and 20 to 23): real files
// analyzed by the real worker, a worker that crashes, a result that
// read_analysis() refuses, and kool_spin missing or killed. These start
// kool_spin, so the build loop's sandbox blocks them (CLAUDE.md).

#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/decode/identity.h>
#include <ks/library/analyses.h>
#include <ks/library/analysis_cache.h>
#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>

#include "analysis_support.h"
#include "jobs_support.h"
#include "library_support.h"
#include "read_support.h"
#include "storage_support.h"
#include "tracks_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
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
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace library = ks::library;
namespace job = ks::analysis_job::test;
using ks::analysis_storage::test::contents_of;
using ks::analysis_storage::test::counts;
using ks::analysis_storage::test::header_for;
using ks::analysis_storage::test::line_for;
using ks::analysis_storage::test::result_of;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::make_folder;
using ks::library_core::test::RunOptions;
using ks::track_loading::test::kWorkerPath;
using ks::track_loading::test::Session;
using namespace std::chrono_literals;

/// The hash the fake analysis worker reports (fake_analysis_worker.cpp):
/// `hash_high` 2, then `hash_low` 1, each big-endian.
constexpr std::array<std::uint8_t, 16> kFakeHash{0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1};

/// Another hash, which no fake answer has.
constexpr std::array<std::uint8_t, 16> kOtherHash{9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};

/// The arguments of `ks-library --library-dir <library> --runtime-dir
/// <runtime> --cache-dir <cache> analyze`.
std::vector<std::string> analyze_args(const fs::path& library, const fs::path& runtime,
                                      const fs::path& cache) {
    return {"--library-dir", library.string(), "--runtime-dir", runtime.string(),
            "--cache-dir",   cache.string(),   "analyze"};
}

/// Runs `ks-library ... analyze`, as analyze_args() has it.
Finished run_analyze(const fs::path& scratch, const fs::path& library, const fs::path& runtime,
                     const fs::path& cache) {
    return ks::library_core::test::run_library(scratch, analyze_args(library, runtime, cache),
                                               RunOptions{.cwd = scratch, .env = {}});
}

/// True if every line of `err` is a progress line.
bool only_progress(const std::string& err) {
    return std::ranges::all_of(lines_of(err), [](const std::string& line) {
        return line.starts_with("ks-library: analyzed ");
    });
}

/// How many lines of `err` are about kool_spin, other than the tracks' own
/// lines.
std::size_t kool_spin_lines(const std::string& err) {
    return static_cast<std::size_t>(std::ranges::count_if(lines_of(err), [](const std::string& l) {
        return l.starts_with("ks-library: ") && l.contains("kool_spin") &&
               !l.contains("unavailable: ");
    }));
}

/// Adds `music` to the library in `library`, and writes a track with `hash`,
/// and a present file of it, for each of `files`, named in `music`, with its
/// status as stat() gives it, as a scan would have stored it.
void seed(const fs::path& library, const fs::path& music,
          const std::vector<std::pair<std::string, std::array<std::uint8_t, 16>>>& files) {
    std::expected<library::Database, library::OpenFailure> db = library::open_writer(library, true);
    REQUIRE(db.has_value());
    REQUIRE(library::add_music_folder(*db, music, std::chrono::system_clock::now()).has_value());
    const SQLite::Database& connection = *db->connection();
    SQLite::Statement find{connection, "SELECT id FROM music_folders WHERE path = ?"};
    find.bind(1, music.string());
    REQUIRE(find.executeStep());
    const std::int64_t folder = find.getColumn(0).getInt64();
    for (const auto& [name, hash] : files) {
        SQLite::Statement track{connection,
                                "INSERT INTO tracks (hash, hash_version, codec, sample_rate, "
                                "channels, frames) VALUES (?, 2, 'mp3', 44100, 2, 441000)"};
        track.bind(1, hash.data(), static_cast<int>(hash.size()));
        track.exec();
        const std::int64_t id = connection.getLastInsertRowid();
        const ks::scanner::test::Status status = ks::scanner::test::status_of(music / name);
        SQLite::Statement file{
            connection,
            "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
            "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
            "grouping, year, track_number, bpm, initial_key) VALUES (?, ?, ?, ?, ?, 1, ?, '', '', "
            "'', '', '', '', '', '', '', '', '', '', '', '')"};
        file.bind(1, folder);
        file.bind(2, name);
        file.bind(3, status.size);
        file.bind(4, status.mtime_ns);
        file.bind(5, status.ctime_ns);
        file.bind(6, id);
        file.exec();
    }
}

/// The library in `library`'s files and tracks, and its analyses.
std::pair<library::Listing, std::vector<library::StoredAnalysis>>
read_library(const fs::path& library) {
    const std::expected<library::Database, library::OpenFailure> db =
        library::open_reader(library, true);
    REQUIRE(db.has_value());
    std::expected<library::Listing, std::string> listing = library::list_files(*db);
    REQUIRE(listing.has_value());
    std::expected<std::vector<library::StoredAnalysis>, std::string> all =
        library::list_analyses(*db);
    CAPTURE(all ? std::string{} : all.error());
    REQUIRE(all.has_value());
    return {std::move(*listing), std::move(*all)};
}

/// The analysis of the track of the file `name` in `music`, if it has one.
std::optional<library::StoredAnalysis>
find_analysis_at(const fs::path& library, const fs::path& music, const std::string& name) {
    const auto [listing, all] = read_library(library);
    const library::Track track = ks::scanner::test::track_of(listing, music, name);
    return ks::analysis_storage::test::find_analysis(all, track.id);
}

/// The analysis of the track of the file `name` in `music`, which must have
/// one.
library::StoredAnalysis analysis_at(const fs::path& library, const fs::path& music,
                                    const std::string& name) {
    const std::optional<library::StoredAnalysis> found = find_analysis_at(library, music, name);
    CAPTURE(name);
    REQUIRE(found.has_value());
    return found.value_or(library::StoredAnalysis{});
}

} // namespace

TEST_CASE("ks-library analyze: real files", "[ks-library][analysis-storage]") {
    const Session session{kWorkerPath};
    const fs::path music = fs::canonical(session.dir()) / "music";
    const fs::path library = session.dir() / "library";
    const fs::path cache = session.dir() / "cache";
    make_folder(music);
    fs::copy_file(job::fixture("drums.flac"), music / "drums.flac");
    job::write_wav(music / "clicks.wav", job::click_track(87.0, 0.25, 20.0, 48'000));
    REQUIRE(ks::library_core::test::run_library(session.dir(), library,
                                                {"folder", "add", music.string()})
                .status == 0);
    const Finished scan = ks::library_core::test::run_library(
        session.dir(), library, {"--runtime-dir", session.dir().string(), "scan"},
        RunOptions{.cwd = session.dir(), .env = {}});
    CAPTURE(scan.err);
    REQUIRE(scan.status == 0);

    const auto before = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
    const Finished first = run_analyze(session.dir(), library, session.dir(), cache);
    const auto after = std::chrono::ceil<std::chrono::seconds>(std::chrono::system_clock::now());
    CAPTURE(first.err, job::contents(session.kool_spin_log()));
    CHECK(first.status == 0);
    CHECK(first.out == line_for(counts(2, 2, 0, 0, 0, 0)) + "\n");
    CHECK(only_progress(first.err));

    // Each track holds what the analyzers find in this process.
    const auto [listing, all] = read_library(library);
    CHECK(all.size() == 2);
    for (const std::string_view name : {"drums.flac", "clicks.wav"}) {
        CAPTURE(name);
        const fs::path path = music / name;
        const job::Signal signal = job::decoded(path);
        const ks::analysis::Analysis found = job::analyze(signal);
        const ks::decode::AudioIdentity identity = ks::read_job::test::identity_of(path);
        const library::AnalyzedFile expected{
            .summary = job::summary_of(found, signal.rate, identity), .analysis = found};
        const library::Track track = ks::scanner::test::track_of(listing, music, name);
        const std::optional<library::StoredAnalysis> found_stored =
            ks::analysis_storage::test::find_analysis(all, track.id);
        REQUIRE(found_stored.has_value());
        const library::StoredAnalysis stored = found_stored.value_or(library::StoredAnalysis{});
        CHECK(stored.analyzed_at >= before);
        CHECK(stored.analyzed_at <= after);
        CHECK(stored == result_of(track.id, expected, {}, stored.analyzed_at));
        CHECK(stored.beats_version == ks::analysis::kBeatsVersion);
        CHECK(stored.loudness_version == ks::analysis::kLoudnessVersion);
        CHECK(stored.waveform_version == ks::analysis::kWaveformVersion);
        const std::expected<library::CacheContents, std::string> cached =
            library::read_cache_file(cache, header_for(track, stored));
        CAPTURE(cached ? std::string{} : cached.error());
        REQUIRE(cached.has_value());
        CHECK(*cached == contents_of(track, expected));
    }

    // A second run has nothing to do, so it needs no kool_spin: no worker
    // starts.
    const Finished second = run_analyze(session.dir(), library, session.dir() / "nowhere", cache);
    CAPTURE(second.err);
    CHECK(second.status == 0);
    CHECK(second.out == line_for(counts(2, 0, 0, 0, 0, 2)) + "\n");
}

TEST_CASE("ks-library analyze: a worker crash flags its track", "[ks-library][analysis-storage]") {
    const Session session{job::kFakeAnalysisWorkerPath};
    const fs::path music = fs::canonical(session.dir()) / "music";
    const fs::path library = session.dir() / "library";
    const fs::path cache = session.dir() / "cache";
    make_folder(music);
    const job::FakeJob good = job::make_job(music, "good", {.end = "analyze 120"});
    const job::FakeJob crash = job::make_job(music, "crash", {.end = "crash"});
    seed(library, music, {{"crash.job", kOtherHash}, {"good.job", kFakeHash}});

    const Finished first = run_analyze(session.dir(), library, session.dir(), cache);
    CAPTURE(first.err, job::contents(session.kool_spin_log()));
    CHECK(first.status == 0);
    CHECK(first.out == line_for(counts(2, 1, 1, 0, 0, 0)) + "\n");
    CHECK(std::ranges::count_if(lines_of(first.err), [&](const std::string& line) {
              return line.starts_with("ks-library: warning: ") &&
                     line.contains(crash.file.string()) && line.contains("refused: ") &&
                     line.contains("signal 11");
          }) == 1);
    const library::StoredAnalysis crashed = analysis_at(library, music, "crash.job");
    CHECK(crashed.refused.value_or("").contains("signal 11"));
    CHECK_FALSE(crashed.sample_rate.has_value());
    const library::StoredAnalysis fine = analysis_at(library, music, "good.job");
    CHECK_FALSE(fine.refused.has_value());
    CHECK(fine.bpm == 120.0);

    // Flagged: a second run asks for neither, so it needs no kool_spin.
    const Finished second = run_analyze(session.dir(), library, session.dir() / "nowhere", cache);
    CAPTURE(second.err);
    CHECK(second.status == 0);
    CHECK(second.out == line_for(counts(2, 0, 0, 0, 0, 2)) + "\n");
}

TEST_CASE("ks-library analyze: an invalid result", "[ks-library][analysis-storage]") {
    const Session session{job::kFakeAnalysisWorkerPath};
    const fs::path music = fs::canonical(session.dir()) / "music";
    const fs::path library = session.dir() / "library";
    const fs::path cache = session.dir() / "cache";
    make_folder(music);
    const job::FakeJob backwards = job::make_job(music, "backwards", {.end = "analyze-backwards"});
    seed(library, music, {{"backwards.job", kFakeHash}});

    const Finished run = run_analyze(session.dir(), library, session.dir(), cache);
    CAPTURE(run.err, job::contents(session.kool_spin_log()));
    CHECK(run.status == 0);
    CHECK(run.out == line_for(counts(1, 0, 1, 0, 0, 0)) + "\n");
    const library::StoredAnalysis refused = analysis_at(library, music, "backwards.job");
    CHECK(refused.refused.value_or("").starts_with("invalid analysis: "));
    CHECK_FALSE(fs::exists(library::cache_file_path(cache, kFakeHash, 2)));
}

TEST_CASE("ks-library analyze: without kool_spin", "[ks-library][analysis-storage]") {
    SECTION("no kool_spin") {
        const ks::library_core::test::TempDir dir;
        const fs::path music = dir.path() / "music";
        const fs::path library = dir.path() / "library";
        make_folder(music);
        ks::library_core::test::write_file(music / "a.mp3", "a\n");
        ks::library_core::test::write_file(music / "b.mp3", "b\n");
        seed(library, music, {{"a.mp3", kFakeHash}, {"b.mp3", kOtherHash}});

        const Finished run =
            run_analyze(dir.path(), library, dir.path() / "nowhere", dir.path() / "cache");
        CAPTURE(run.err);
        CHECK(run.status == 1);
        CHECK(run.out == line_for(counts(2, 0, 0, 2, 0, 0)) + "\n");
        CHECK(kool_spin_lines(run.err) == 1);
        CHECK(read_library(library).second.empty());
    }

    SECTION("kool_spin killed while a job is held") {
        Session session{job::kFakeAnalysisWorkerPath, {"--library-workers", "1"}};
        const fs::path music = fs::canonical(session.dir()) / "music";
        const fs::path library = session.dir() / "library";
        const fs::path cache = session.dir() / "cache";
        make_folder(music);
        const job::FakeJob first = job::make_job(music, "a", {.end = "analyze 120"});
        const job::FakeJob held = job::make_job(music, "z", {.end = "analyze 120", .held = true});
        seed(library, music, {{"a.job", kFakeHash}, {"z.job", kOtherHash}});

        ks::library_core::test::Process run{session.dir(), ks::library_core::test::kLibraryPath,
                                            analyze_args(library, session.dir(), cache),
                                            RunOptions{.cwd = session.dir(), .env = {}}};
        // One worker, so the track before it has been answered.
        REQUIRE(ks::scanner::test::eventually(
            [&] { return held.worker().has_value() || run.wait(0ms).has_value(); }, 30s));
        CAPTURE(run.err());
        REQUIRE(held.worker().has_value());
        session.process().signal(SIGKILL);
        CHECK(run.wait(20s) == 1);
        CAPTURE(run.err());
        CHECK(kool_spin_lines(run.err()) == 1);

        CHECK(analysis_at(library, music, "a.job").bpm == 120.0);
        CHECK_FALSE(find_analysis_at(library, music, "z.job").has_value());
    }
}
