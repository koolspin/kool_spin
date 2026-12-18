// SPDX-License-Identifier: GPL-3.0-or-later
// Schema version 4's `analyses` and list_analyses()
// (specs/analysis-storage/spec.md requirements 1, 2, and 27), on rows written
// by SQL.

#include <ks/library/analyses.h>

#include <ks/library/database.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using std::chrono::seconds;
using std::chrono::sys_seconds;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-analyses-XXXXXX").string();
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

void insert_tracks(SQLite::Database& db) {
    db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (3, x'000102030405060708090A0B0C0D0E0F', 2, 'mp3', 44100, 2, 1000), "
            "(5, x'FFEEDDCCBBAA99887766554433221100', 2, 'flac', 48000, 2, 2000)");
}

} // namespace

TEST_CASE("Analyses: schema version 4 has the analyses table", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto writer = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(writer.has_value());
    CHECK(ks::library::kSchemaVersion == 4);
    CHECK(writer->schema_version() == 4);
    SQLite::Statement count{*writer->connection(),
                            "SELECT count(*) FROM sqlite_schema WHERE type = 'table' AND name = "
                            "'analyses'"};
    REQUIRE(count.executeStep());
    CHECK(count.getColumn(0).getInt64() == 1);
}

TEST_CASE("Analyses: an empty library lists nothing", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    const auto missing = ks::library::open_reader(library, true);
    REQUIRE(missing.has_value());
    const auto none = ks::library::list_analyses(*missing);
    REQUIRE(none.has_value());
    CHECK(none->empty());

    const auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    const auto empty = ks::library::list_analyses(*writer);
    REQUIRE(empty.has_value());
    CHECK(empty->empty());
}

TEST_CASE("Analyses: a result and a refusal read back", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto writer = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();
    insert_tracks(db);
    db.exec("INSERT INTO analyses (track_id, beats_version, loudness_version, waveform_version, "
            "analyzed_at, refused, sample_rate, frames, bpm, first_beat, beats, integrated, "
            "loudness_range, true_peak, points) VALUES "
            "(5, 1, 2, 3, 1700000000, 'no audio', NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, "
            "NULL), "
            "(3, 1, 1, 1, 1700000001, NULL, 44100, 1000, 128.5, 0.25, 4, -9.5, 6.0, -0.5, 10)");

    const auto analyses = ks::library::list_analyses(*writer);
    REQUIRE(analyses.has_value());
    REQUIRE(analyses->size() == 2);

    const ks::library::StoredAnalysis result{
        .track_id = 3,
        .beats_version = 1,
        .loudness_version = 1,
        .waveform_version = 1,
        .analyzed_at = sys_seconds{seconds{1700000001}},
        .refused = std::nullopt,
        .sample_rate = 44100,
        .frames = 1000,
        .bpm = 128.5,
        .first_beat = 0.25,
        .beats = 4,
        .integrated = -9.5,
        .loudness_range = 6.0,
        .true_peak = -0.5,
        .points = 10,
    };
    CHECK(analyses->at(0) == result);

    const ks::library::StoredAnalysis refusal{
        .track_id = 5,
        .beats_version = 1,
        .loudness_version = 2,
        .waveform_version = 3,
        .analyzed_at = sys_seconds{seconds{1700000000}},
        .refused = "no audio",
        .sample_rate = std::nullopt,
        .frames = std::nullopt,
        .bpm = std::nullopt,
        .first_beat = std::nullopt,
        .beats = std::nullopt,
        .integrated = std::nullopt,
        .loudness_range = std::nullopt,
        .true_peak = std::nullopt,
        .points = std::nullopt,
    };
    CHECK(analyses->at(1) == refusal);
}

TEST_CASE("Analyses: a result without a grid or loudness reads back empty", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto writer = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();
    insert_tracks(db);
    db.exec("INSERT INTO analyses (track_id, beats_version, loudness_version, waveform_version, "
            "analyzed_at, sample_rate, frames, beats, loudness_range, points) VALUES "
            "(3, 1, 1, 1, 0, 44100, 1000, 0, 0.0, 10)");
    const auto analyses = ks::library::list_analyses(*writer);
    REQUIRE(analyses.has_value());
    REQUIRE(analyses->size() == 1);
    const auto& row = analyses->front();
    CHECK(!row.refused.has_value());
    CHECK(!row.bpm.has_value());
    CHECK(!row.first_beat.has_value());
    CHECK(!row.integrated.has_value());
    CHECK(!row.true_peak.has_value());
    CHECK(row.beats == 0U);
}

TEST_CASE("Analyses: the schema refuses mixed rows, and a track's removal removes its analysis",
          "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto writer = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();
    insert_tracks(db);
    // A refusal with a result's value.
    CHECK_THROWS(db.exec("INSERT INTO analyses (track_id, beats_version, loudness_version, "
                         "waveform_version, analyzed_at, refused, frames) VALUES "
                         "(3, 1, 1, 1, 0, 'x', 5)"));
    // A bpm without a first beat.
    CHECK_THROWS(db.exec("INSERT INTO analyses (track_id, beats_version, loudness_version, "
                         "waveform_version, analyzed_at, sample_rate, frames, bpm, beats, "
                         "loudness_range, points) VALUES (3, 1, 1, 1, 0, 44100, 1, 120.0, 0, "
                         "0.0, 0)"));
    // A version of 0.
    CHECK_THROWS(db.exec("INSERT INTO analyses (track_id, beats_version, loudness_version, "
                         "waveform_version, analyzed_at, refused) VALUES (3, 0, 1, 1, 0, 'x')"));

    db.exec("INSERT INTO analyses (track_id, beats_version, loudness_version, waveform_version, "
            "analyzed_at, refused) VALUES (3, 1, 1, 1, 0, 'x')");
    db.exec("DELETE FROM tracks WHERE id = 3");
    const auto analyses = ks::library::list_analyses(*writer);
    REQUIRE(analyses.has_value());
    CHECK(analyses->empty());
}
