// SPDX-License-Identifier: GPL-3.0-or-later
// Which tracks an analyze() run covers, and which need analyzing
// (specs/analysis-storage/spec.md requirements 10, 11, and 24), on rows
// written by SQL: the private plan_analysis().

#include "analyze_plan.h"

#include <ks/library/analysis_cache.h>
#include <ks/library/analyze.h>
#include <ks/library/database.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library::AnalyzeError;
using ks::library::AnalyzerVersions;
using ks::library::detail::AnalysisPlan;
using ks::library::detail::KnownAnalysis;
using ks::library::detail::plan_analysis;
using ks::library::detail::PlannedTrack;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-analyze-plan-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = name;
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

/// A track's hash: every byte `byte`.
std::array<std::uint8_t, 16> hash_of(std::uint8_t byte) {
    std::array<std::uint8_t, 16> hash{};
    hash.fill(byte);
    return hash;
}

/// A library with music folders `<dir>/a` and `<dir>/b` (ids 1 and 2, both
/// made), and a cache folder `<dir>/cache`.
class Library {
public:
    Library() : database_{writer(dir_.path() / "library")} {
        REQUIRE(!dir_.path().empty());
        fs::create_directory(a());
        fs::create_directory(b());
        fs::create_directory(cache());
        SQLite::Statement add{db(),
                              "INSERT INTO music_folders (id, path, added_at) VALUES (?, ?, 0)"};
        for (const auto& [id, path] : {std::pair{1, a()}, std::pair{2, b()}}) {
            add.bind(1, id);
            add.bind(2, path.string());
            add.exec();
            add.reset();
        }
    }

    [[nodiscard]] SQLite::Database& db() { return *database_.connection(); }
    [[nodiscard]] fs::path a() const { return dir_.path() / "a"; }
    [[nodiscard]] fs::path b() const { return dir_.path() / "b"; }
    [[nodiscard]] fs::path cache() const { return dir_.path() / "cache"; }

    /// Adds track `id`, whose hash is every byte `id`, at hash version 2.
    void track(std::int64_t id) {
        SQLite::Statement add{db(), "INSERT INTO tracks (id, hash, hash_version, codec, "
                                    "sample_rate, channels, frames) VALUES (?, ?, 2, 'mp3', "
                                    "44100, 2, 4410)"};
        const auto hash = hash_of(static_cast<std::uint8_t>(id));
        add.bind(1, id);
        add.bind(2, hash.data(), static_cast<int>(hash.size()));
        add.exec();
    }

    /// Adds a file of track `track` (none: refused) at `path` in folder
    /// `folder`, with size `size`.
    void file(std::int64_t folder, const std::string& path, std::optional<std::int64_t> track,
              std::int64_t size = 100, bool missing = false) {
        SQLite::Statement add{
            db(), "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, "
                  "missing_since, track_id, refused, title, artist, album, album_artist, genre, "
                  "comment, composer, remixer, label, grouping, year, track_number, bpm, "
                  "initial_key) VALUES (?, ?, ?, 11, 12, 0, ?, ?, ?, '', '', '', '', '', '', "
                  "'', '', '', '', '', '', '', '')"};
        add.bind(1, folder);
        add.bind(2, path);
        add.bind(3, size);
        if (missing) {
            add.bind(4, 5);
        }
        if (track) {
            add.bind(5, *track);
        } else {
            add.bind(6, "no audio");
        }
        add.exec();
    }

    /// Stores an analysis of track `id`: a result, or a refusal.
    void analysis(std::int64_t id, AnalyzerVersions versions, bool refused) {
        SQLite::Statement add{
            db(), refused
                      ? "INSERT INTO analyses (track_id, beats_version, loudness_version, "
                        "waveform_version, analyzed_at, refused) VALUES (?, ?, ?, ?, 0, 'bad')"
                      : "INSERT INTO analyses (track_id, beats_version, loudness_version, "
                        "waveform_version, analyzed_at, sample_rate, frames, beats, "
                        "loudness_range, points) VALUES (?, ?, ?, ?, 0, 44100, 4410, 2, 1.0, 10)"};
        add.bind(1, id);
        add.bind(2, versions.beats);
        add.bind(3, versions.loudness);
        add.bind(4, versions.waveform);
        add.exec();
    }

    /// Writes the cache file of track `id`'s result, as analysis() stores it.
    void cache_file(std::int64_t id, AnalyzerVersions versions) const {
        ks::library::CacheContents contents{.hash = hash_of(static_cast<std::uint8_t>(id)),
                                            .hash_version = 2,
                                            .beats_version = versions.beats,
                                            .waveform_version = versions.waveform,
                                            .sample_rate = 44100,
                                            .frames = 4410,
                                            .beats = {10, 20},
                                            .points = {}};
        contents.points.resize(10);
        REQUIRE(ks::library::write_cache_file(cache(), contents).has_value());
    }

    [[nodiscard]] AnalysisPlan plan(const std::vector<fs::path>& named = {}, bool all = false,
                                    AnalyzerVersions versions = {}) {
        auto planned = plan_analysis(db(), named, cache(), all, versions);
        REQUIRE(planned.has_value());
        return std::move(*planned);
    }

private:
    static ks::library::Database writer(const fs::path& folder) {
        auto opened = ks::library::open_writer(folder, true);
        REQUIRE(opened.has_value());
        return std::move(opened).value();
    }

    TempDir dir_;
    ks::library::Database database_;
};

std::vector<std::int64_t> ids(const AnalysisPlan& plan) {
    std::vector<std::int64_t> found;
    found.reserve(plan.tracks.size());
    for (const PlannedTrack& track : plan.tracks) {
        found.push_back(track.id);
    }
    return found;
}

const PlannedTrack& track_of(const AnalysisPlan& plan, std::int64_t id) {
    const auto at = std::ranges::find(plan.tracks, id, &PlannedTrack::id);
    REQUIRE(at != plan.tracks.end());
    return *at;
}

} // namespace

TEST_CASE("plan_analysis: an empty library covers nothing", "[library]") {
    Library library;
    const AnalysisPlan plan = library.plan();
    REQUIRE(plan.folders.size() == 2);
    CHECK(plan.tracks.empty());
}

TEST_CASE("plan_analysis: candidates are present files, in folder then path order", "[library]") {
    Library library;
    for (const std::int64_t id : {1, 2, 3, 4}) {
        library.track(id);
    }
    library.file(2, "z.mp3", 1, 300);
    library.file(1, "y.mp3", 1, 200);
    library.file(1, "a.mp3", 2);
    library.file(1, "gone.mp3", 3, 100, true);
    library.file(1, "refused.mp3", std::nullopt);
    library.file(2, "Z.mp3", 4);

    const AnalysisPlan plan = library.plan();
    REQUIRE(plan.folders.size() == 2);
    CHECK(plan.folders.at(0).path == library.a().string());
    CHECK(!plan.folders.at(0).offline);
    CHECK(!plan.folders.at(1).offline);
    // Track 3 has only a missing file, so no candidates.
    CHECK(ids(plan) == std::vector<std::int64_t>{2, 1, 4});

    const PlannedTrack& one = track_of(plan, 1);
    REQUIRE(one.candidates.size() == 2);
    CHECK(one.candidates.at(0).full_path == (library.a() / "y.mp3").string());
    CHECK(one.candidates.at(0).status.size == 200);
    CHECK(one.candidates.at(0).status.mtime_ns == 11);
    CHECK(one.candidates.at(0).status.ctime_ns == 12);
    CHECK(one.candidates.at(1).full_path == (library.b() / "z.mp3").string());
    CHECK(one.hash == hash_of(1));
    CHECK(one.hash_version == 2);
    CHECK(!one.analysis);
    CHECK(one.needs_analyzing);
}

TEST_CASE("plan_analysis: folders named narrow the candidates", "[library]") {
    Library library;
    library.track(1);
    library.track(2);
    library.file(1, "y.mp3", 1);
    library.file(2, "z.mp3", 1);
    library.file(1, "only-a.mp3", 2);

    const AnalysisPlan plan = library.plan({library.b(), library.b()});
    REQUIRE(plan.folders.size() == 1);
    CHECK(plan.folders.at(0).id == 2);
    CHECK(ids(plan) == std::vector<std::int64_t>{1});
    REQUIRE(track_of(plan, 1).candidates.size() == 1);
    CHECK(track_of(plan, 1).candidates.at(0).full_path == (library.b() / "z.mp3").string());

    const auto unknown =
        plan_analysis(library.db(), {library.a() / "nowhere"}, library.cache(), false, {});
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().error == AnalyzeError::NotFound);
    CHECK(unknown.error().message.contains("isn't a music folder in the library"));
}

TEST_CASE("plan_analysis: an offline folder's files aren't candidates", "[library]") {
    Library library;
    library.track(1);
    library.track(2);
    library.file(1, "y.mp3", 1);
    library.file(2, "z.mp3", 2);
    fs::remove(library.b());

    AnalysisPlan plan = library.plan();
    REQUIRE(plan.folders.size() == 2);
    CHECK(!plan.folders.at(0).offline);
    REQUIRE(plan.folders.at(1).offline);
    CHECK(!plan.folders.at(1).offline.value_or("").empty());
    CHECK(ids(plan) == std::vector<std::int64_t>{1});

    // A file in its place is offline too.
    std::ofstream{library.b()} << "not a folder";
    plan = library.plan();
    REQUIRE(plan.folders.at(1).offline);
    CHECK(ids(plan) == std::vector<std::int64_t>{1});
}

TEST_CASE("plan_analysis: which tracks need analyzing", "[library]") {
    Library library;
    const AnalyzerVersions run{.beats = 3, .loudness = 4, .waveform = 5};
    for (const std::int64_t id : {1, 2, 3, 4, 5, 6, 7, 8}) {
        library.track(id);
        library.file(1, std::to_string(id) + ".mp3", id);
    }
    // 1: none. 2: a current result with its cache file. 3: a current result
    // with no cache file. 4: a current result whose cache file was written
    // by other versions. 5: a refusal by the run's versions. 6: a refusal by
    // others. 7 and 8: a result by others, with a cache file.
    library.analysis(2, run, false);
    library.cache_file(2, run);
    library.analysis(3, run, false);
    library.analysis(4, run, false);
    library.cache_file(4, {.beats = 9, .loudness = 4, .waveform = 5});
    library.analysis(5, run, true);
    library.analysis(6, {.beats = 3, .loudness = 9, .waveform = 5}, true);
    const AnalyzerVersions old_waveform{.beats = 3, .loudness = 4, .waveform = 1};
    library.analysis(7, old_waveform, false);
    library.cache_file(7, old_waveform);
    library.analysis(8, {.beats = 3, .loudness = 2, .waveform = 5}, false);
    library.cache_file(8, run);

    const AnalysisPlan plan = library.plan({}, false, run);
    REQUIRE(plan.tracks.size() == 8);
    CHECK(track_of(plan, 1).needs_analyzing);
    CHECK(!track_of(plan, 2).needs_analyzing);
    CHECK(track_of(plan, 3).needs_analyzing);
    CHECK(track_of(plan, 4).needs_analyzing);
    CHECK(!track_of(plan, 5).needs_analyzing);
    CHECK(track_of(plan, 6).needs_analyzing);
    CHECK(track_of(plan, 7).needs_analyzing);
    CHECK(track_of(plan, 8).needs_analyzing);

    REQUIRE(track_of(plan, 2).analysis);
    const KnownAnalysis current = track_of(plan, 2).analysis.value_or(KnownAnalysis{});
    CHECK(current.versions == run);
    REQUIRE(current.result);
    const ks::library::CacheHeader header = current.result.value_or(ks::library::CacheHeader{});
    CHECK(header.hash == hash_of(2));
    CHECK(header.frames == 4410);
    CHECK(header.points == 10);
    REQUIRE(track_of(plan, 5).analysis);
    CHECK(!track_of(plan, 5).analysis.value_or(KnownAnalysis{}).result);

    // --all: every track with candidates.
    const AnalysisPlan all = library.plan({}, true, run);
    CHECK(std::ranges::all_of(all.tracks, &PlannedTrack::needs_analyzing));
}
