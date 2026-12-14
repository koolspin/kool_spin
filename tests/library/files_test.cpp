// SPDX-License-Identifier: GPL-3.0-or-later
// list_files() (specs/scanner/spec.md requirements 2, 3, and 28), on rows
// written by SQL, and the cascade when a music folder is removed
// (requirement 5).

#include <ks/library/files.h>

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/folders.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdint>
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
        std::string name = (fs::temp_directory_path() / "ks-files-XXXXXX").string();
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

constexpr const char* kTagValues =
    "'t', 'ar', 'al', 'aa', 'g', 'c', 'co', 're', 'la', 'gr', 'y', 'tn', 'b', 'k'";

} // namespace

TEST_CASE("Library files: an empty library lists nothing", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    // A reader with no database at all.
    const auto missing = ks::library::open_reader(library, true);
    REQUIRE(missing.has_value());
    const auto none = ks::library::list_files(*missing);
    REQUIRE(none.has_value());
    CHECK(none->files.empty());
    CHECK(none->tracks.empty());

    // A writer's new database.
    const auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    const auto listing = ks::library::list_files(*writer);
    REQUIRE(listing.has_value());
    CHECK(listing->files.empty());
    CHECK(listing->tracks.empty());
}

TEST_CASE("Library files: rows read back with every column", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();

    db.exec("INSERT INTO music_folders (id, path, added_at, scanned_at) VALUES "
            "(1, '/b', 10, 20), (2, '/a', 11, NULL)");
    db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (7, x'000102030405060708090A0B0C0D0E0F', 2, 'mp3', 44100, 2, 123456789012), "
            "(3, x'FFEEDDCCBBAA99887766554433221100', 1, 'flac', 48000, 1, 5)");
    db.exec(std::string{"INSERT INTO files (id, folder_id, path, size, mtime_ns, ctime_ns, "
                        "added_at, missing_since, track_id, refused, title, artist, album, "
                        "album_artist, genre, comment, composer, remixer, label, grouping, year, "
                        "track_number, bpm, initial_key) VALUES "
                        "(5, 1, 'x/z.mp3', 100, 1000000000123, 2000000000456, 30, NULL, 7, "
                        "NULL, "} +
            kTagValues +
            "), "
            "(6, 1, 'x/Y.mp3', 1, 2, 3, 31, 40, NULL, 'not audio', "
            "'', '', '', '', '', '', '', '', '', '', '', '', '', ''), "
            "(8, 2, 'b.flac', 4, 5, 6, 32, NULL, 3, NULL, " +
            kTagValues + ")");

    const auto listing = ks::library::list_files(*writer);
    REQUIRE(listing.has_value());
    REQUIRE(listing->files.size() == 3);

    // Sorted by folder path, then path, by bytes ('Y' before 'z').
    const ks::library::File& first = listing->files.at(0);
    CHECK(first.id == 8);
    CHECK(first.folder_id == 2);
    CHECK(first.folder == "/a");
    CHECK(first.path == "b.flac");
    CHECK(first.track_id == 3);

    const ks::library::File& refused = listing->files.at(1);
    CHECK(refused.id == 6);
    CHECK(refused.folder == "/b");
    CHECK(refused.path == "x/Y.mp3");
    CHECK(refused.size == 1);
    CHECK(refused.mtime_ns == 2);
    CHECK(refused.ctime_ns == 3);
    CHECK(refused.added_at == sys_seconds{seconds{31}});
    CHECK(refused.missing_since == sys_seconds{seconds{40}});
    CHECK_FALSE(refused.track_id.has_value());
    CHECK(refused.refused == "not audio");
    for (const std::string& tag : refused.tags) {
        CHECK(tag.empty());
    }

    const ks::library::File& read = listing->files.at(2);
    CHECK(read.id == 5);
    CHECK(read.folder_id == 1);
    CHECK(read.path == "x/z.mp3");
    CHECK(read.size == 100);
    CHECK(read.mtime_ns == 1000000000123);
    CHECK(read.ctime_ns == 2000000000456);
    CHECK(read.added_at == sys_seconds{seconds{30}});
    CHECK_FALSE(read.missing_since.has_value());
    CHECK(read.track_id == 7);
    CHECK_FALSE(read.refused.has_value());
    const std::array<std::string, ks::ipc::kTagFieldCount> tags{
        "t", "ar", "al", "aa", "g", "c", "co", "re", "la", "gr", "y", "tn", "b", "k"};
    CHECK(read.tags == tags);
    CHECK(read.tags.at(static_cast<std::size_t>(ks::ipc::TagField::Key)) == "k");

    // Tracks by id.
    REQUIRE(listing->tracks.size() == 2);
    const ks::library::Track& low = listing->tracks.at(0);
    CHECK(low.id == 3);
    CHECK(low.hash.at(0) == 0xFF);
    CHECK(low.hash.at(15) == 0x00);
    CHECK(low.hash_version == 1);
    CHECK(low.codec == "flac");
    CHECK(low.sample_rate == 48000);
    CHECK(low.channels == 1);
    CHECK(low.frames == 5);
    const ks::library::Track& high = listing->tracks.at(1);
    CHECK(high.id == 7);
    const std::array<std::uint8_t, 16> hash{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    CHECK(high.hash == hash);
    CHECK(high.frames == 123456789012U);

    // scanned_at comes back through music_folders().
    const auto folders = ks::library::music_folders(*writer);
    REQUIRE(folders.has_value());
    REQUIRE(folders->size() == 2);
    CHECK_FALSE(folders->at(0).scanned_at.has_value());
    CHECK(folders->at(1).scanned_at == sys_seconds{seconds{20}});
}

TEST_CASE("Library files: removing a music folder drops its files", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    SQLite::Database& db = *writer->connection();

    db.exec("INSERT INTO music_folders (id, path, added_at) VALUES "
            "(1, '/gone', 10), (2, '/kept', 10)");
    db.exec("INSERT INTO tracks (id, hash, hash_version, codec, sample_rate, channels, frames) "
            "VALUES (1, zeroblob(16), 2, 'mp3', 44100, 2, 1)");
    db.exec(std::string{"INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, "
                        "added_at, track_id, title, artist, album, album_artist, genre, "
                        "comment, composer, remixer, label, grouping, year, track_number, bpm, "
                        "initial_key) VALUES (1, 'a.mp3', 1, 1, 1, 1, 1, "} +
            kTagValues + "), (2, 'b.mp3', 1, 1, 1, 1, 1, " + kTagValues + ")");

    const auto removed = ks::library::remove_music_folder(*writer, "/gone");
    REQUIRE(removed.has_value());

    const auto listing = ks::library::list_files(*writer);
    REQUIRE(listing.has_value());
    REQUIRE(listing->files.size() == 1);
    CHECK(listing->files.at(0).folder == "/kept");
    // The track outlives its file (requirement 4).
    CHECK(listing->tracks.size() == 1);
}
