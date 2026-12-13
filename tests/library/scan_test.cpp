// SPDX-License-Identifier: GPL-3.0-or-later
// scan()'s walks (specs/scanner/spec.md requirements 11 to 14, 19, 21, 22,
// and 25 to 28), with no reader: the walk's transaction, offline folders,
// the folders named, a reader's database, and describe().

#include <ks/library/scan.h>

#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>

#include "walk.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using std::chrono::seconds;
using std::chrono::sys_seconds;

const sys_seconds kStart{seconds{1'800'000'000}};

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-scan-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = fs::canonical(name);
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::permissions(path_ / "music" / "locked", fs::perms::owner_all, ignored);
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

void touch(const fs::path& path, const std::string& text = "x") {
    fs::create_directories(path.parent_path());
    std::ofstream{path} << text;
}

/// The status the walk gives the music file `relative` in `root`.
ks::library::detail::FileStatus status_of(const fs::path& root, const std::string& relative) {
    const auto walked = ks::library::detail::walk_folder(root);
    REQUIRE(walked.has_value());
    const auto at =
        std::ranges::find(walked->files, relative, &ks::library::detail::FoundFile::path);
    REQUIRE(at != walked->files.end());
    return at->status;
}

/// Writes a file's row, read, with track 1.
void insert_row(SQLite::Database& db, std::int64_t folder, const std::string& path,
                ks::library::detail::FileStatus status, std::optional<std::int64_t> missing) {
    db.exec("INSERT OR IGNORE INTO tracks (id, hash, hash_version, codec, sample_rate, channels, "
            "frames) VALUES (1, zeroblob(16), 2, 'mp3', 44100, 2, 1)");
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, "
            "missing_since, track_id, title, artist, album, album_artist, genre, comment, "
            "composer, remixer, label, grouping, year, track_number, bpm, initial_key) VALUES "
            "(?, ?, ?, ?, ?, 1, ?, 1, '', '', '', '', '', '', '', '', '', '', '', '', '', '')"};
    insert.bind(1, folder);
    insert.bind(2, path);
    insert.bind(3, status.size);
    insert.bind(4, status.mtime_ns);
    insert.bind(5, status.ctime_ns);
    if (missing) {
        insert.bind(6, *missing);
    } else {
        insert.bind(6);
    }
    insert.exec();
}

std::int64_t folder_id(SQLite::Database& db, const fs::path& path) {
    SQLite::Statement query{db, "SELECT id FROM music_folders WHERE path = ?"};
    query.bind(1, path.string());
    REQUIRE(query.executeStep());
    return query.getColumn(0).getInt64();
}

const ks::library::File& file_at(const ks::library::Listing& listing, const std::string& path) {
    const auto at = std::ranges::find(listing.files, path, &ks::library::File::path);
    REQUIRE(at != listing.files.end());
    return *at;
}

std::optional<sys_seconds> scanned_at(const ks::library::Database& db, const fs::path& path) {
    const auto folders = ks::library::music_folders(db);
    REQUIRE(folders.has_value());
    const auto at = std::ranges::find(*folders, path.string(), &ks::library::MusicFolder::path);
    REQUIRE(at != folders->end());
    return at->scanned_at;
}

ks::library::ScanOptions options() {
    ks::library::ScanOptions options;
    options.start = kStart;
    return options;
}

/// A connect that counts its calls, and gives no reader.
struct Counting {
    int calls = 0;
    ks::library::Connect connect() {
        return [this]() -> std::expected<std::unique_ptr<ks::library::Reader>, std::string> {
            ++calls;
            return std::unexpected{std::string{"no reader in this test"}};
        };
    }
};

bool contains(const std::vector<std::string>& lines, const std::string& part) {
    return std::ranges::any_of(lines, [&](const std::string& line) { return line.contains(part); });
}

} // namespace

TEST_CASE("scan: describe()'s line", "[library]") {
    const ks::library::FolderReport report{.path = "/music",
                                           .offline = false,
                                           .counts = {.found = 10000,
                                                      .added = 12,
                                                      .moved = 1,
                                                      .changed = 3,
                                                      .unchanged = 9981,
                                                      .refused = 1,
                                                      .unavailable = 2,
                                                      .missing = 2,
                                                      .skipped = 1}};
    CHECK(ks::library::describe(report) ==
          "/music: 10000 found, 12 new, 1 moved, 3 changed, 9981 unchanged, 1 refused, "
          "2 unavailable, 2 missing, 1 skipped");
}

TEST_CASE("scan: a reader's database is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    {
        REQUIRE(ks::library::open_writer(library, true).has_value());
    }
    auto reader = ks::library::open_reader(library, true);
    REQUIRE(reader.has_value());
    Counting counting;
    const auto report = ks::library::scan(*reader, options(), counting.connect());
    REQUIRE_FALSE(report.has_value());
    CHECK(report.error().error == ks::library::ScanError::ReadOnly);
    CHECK(counting.calls == 0);
}

TEST_CASE("scan: no music folders", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    Counting counting;
    const auto report = ks::library::scan(*db, options(), counting.connect());
    REQUIRE(report.has_value());
    CHECK(report->whole);
    CHECK(report->folders.empty());
    CHECK(report->messages.empty());
    CHECK(counting.calls == 0);
}

TEST_CASE("scan: the folders named", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    const fs::path a = dir.path() / "a";
    const fs::path b = dir.path() / "b";
    fs::create_directories(a);
    fs::create_directories(b);
    REQUIRE(ks::library::add_music_folder(*db, a, kStart).has_value());
    REQUIRE(ks::library::add_music_folder(*db, b, kStart).has_value());
    Counting counting;

    SECTION("one that isn't in the library scans nothing") {
        ks::library::ScanOptions named = options();
        named.folders = {a, dir.path() / "c"};
        const auto report = ks::library::scan(*db, named, counting.connect());
        REQUIRE_FALSE(report.has_value());
        CHECK(report.error().error == ks::library::ScanError::NotFound);
        CHECK(report.error().message.contains("/c"));
        CHECK_FALSE(scanned_at(*db, a).has_value());
    }

    SECTION("one named twice, lexically, is scanned once") {
        ks::library::ScanOptions named = options();
        named.folders = {b, b / "." / "", a / ".." / "b"};
        const auto report = ks::library::scan(*db, named, counting.connect());
        REQUIRE(report.has_value());
        REQUIRE(report->folders.size() == 1);
        CHECK(report->folders.front().path == b.string());
        CHECK(report->whole);
        CHECK(scanned_at(*db, b) == kStart);
        CHECK_FALSE(scanned_at(*db, a).has_value());
    }
    CHECK(counting.calls == 0);
}

TEST_CASE("scan: the walk's transaction", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    const fs::path music = dir.path() / "music";
    touch(music / "same.mp3");
    touch(music / "back.mp3");
    touch(music / "changed.mp3");
    touch(music / "new.mp3");
    REQUIRE(ks::library::add_music_folder(*db, music, kStart).has_value());
    SQLite::Database& sql = *db->connection();
    const std::int64_t id = folder_id(sql, music);
    insert_row(sql, id, "same.mp3", status_of(music, "same.mp3"), std::nullopt);
    insert_row(sql, id, "back.mp3", status_of(music, "back.mp3"), 5);
    ks::library::detail::FileStatus old = status_of(music, "changed.mp3");
    old.mtime_ns -= 1;
    insert_row(sql, id, "changed.mp3", old, std::nullopt);
    insert_row(sql, id, "gone.mp3", {}, std::nullopt);
    insert_row(sql, id, "long gone.mp3", {}, 7);

    Counting counting;
    const auto report = ks::library::scan(*db, options(), counting.connect());
    REQUIRE(report.has_value());
    CAPTURE(report->messages);
    // With no reader, the files that need reading are unavailable.
    CHECK(report->messages == std::vector<std::string>{"no reader in this test"});
    REQUIRE(report->folders.size() == 1);
    CHECK(report->folders.front().counts == ks::library::FolderCounts{.found = 4,
                                                                      .added = 0,
                                                                      .moved = 0,
                                                                      .changed = 0,
                                                                      .unchanged = 2,
                                                                      .refused = 0,
                                                                      .unavailable = 2,
                                                                      .missing = 1,
                                                                      .skipped = 0});
    CHECK_FALSE(report->whole);
    CHECK(counting.calls == 1);
    CHECK_FALSE(scanned_at(*db, music).has_value());

    const auto listing = ks::library::list_files(*db);
    REQUIRE(listing.has_value());
    CHECK(listing->files.size() == 5);
    CHECK_FALSE(file_at(*listing, "same.mp3").missing_since.has_value());
    CHECK_FALSE(file_at(*listing, "back.mp3").missing_since.has_value());
    CHECK(file_at(*listing, "changed.mp3").mtime_ns == old.mtime_ns);
    CHECK(file_at(*listing, "gone.mp3").missing_since == kStart);
    CHECK(file_at(*listing, "long gone.mp3").missing_since == sys_seconds{seconds{7}});

    SECTION("a later scan doesn't count the missing again") {
        const auto again = ks::library::scan(*db, options(), counting.connect());
        REQUIRE(again.has_value());
        CHECK(again->folders.front().counts.missing == 0);
    }

    SECTION("--full has every file read") {
        ks::library::ScanOptions full = options();
        full.full = true;
        const auto again = ks::library::scan(*db, full, counting.connect());
        REQUIRE(again.has_value());
        CHECK(again->folders.front().counts.unchanged == 0);
        CHECK(again->folders.front().counts.unavailable == 4);
    }
}

TEST_CASE("scan: a folder scanned whole gets scanned_at", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    const fs::path music = dir.path() / "music";
    touch(music / "sub" / "a.flac");
    touch(music / "notes.txt");
    REQUIRE(ks::library::add_music_folder(*db, music, kStart).has_value());
    insert_row(*db->connection(), folder_id(*db->connection(), music), "sub/a.flac",
               status_of(music, "sub/a.flac"), std::nullopt);

    Counting counting;
    const auto report = ks::library::scan(*db, options(), counting.connect());
    REQUIRE(report.has_value());
    CHECK(report->whole);
    CHECK(report->folders.front().counts.found == 1);
    CHECK(report->folders.front().counts.unchanged == 1);
    CHECK(scanned_at(*db, music) == kStart);
    CHECK(counting.calls == 0);
}

TEST_CASE("scan: offline folders", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    SQLite::Database& sql = *db->connection();
    const fs::path gone = dir.path() / "gone";
    const fs::path emptied = dir.path() / "emptied";
    const fs::path empty = dir.path() / "empty";
    for (const fs::path& folder : {gone, emptied, empty}) {
        fs::create_directories(folder);
        REQUIRE(ks::library::add_music_folder(*db, folder, kStart).has_value());
    }
    insert_row(sql, folder_id(sql, gone), "a.mp3", {}, std::nullopt);
    insert_row(sql, folder_id(sql, emptied), "b.mp3", {}, std::nullopt);
    insert_row(sql, folder_id(sql, emptied), "c.mp3", {}, std::nullopt);
    insert_row(sql, folder_id(sql, emptied), "d.mp3", {}, 3);
    insert_row(sql, folder_id(sql, empty), "e.mp3", {}, 3);
    fs::remove(gone);

    Counting counting;
    const auto report = ks::library::scan(*db, options(), counting.connect());
    REQUIRE(report.has_value());
    CAPTURE(report->messages);
    CHECK_FALSE(report->whole);
    REQUIRE(report->folders.size() == 3);
    // Sorted by the bytes of their paths: emptied, empty, gone.
    CHECK(report->folders.at(0).path == emptied.string());
    CHECK(report->folders.at(0).offline);
    CHECK(report->folders.at(1).path == empty.string());
    CHECK_FALSE(report->folders.at(1).offline);
    CHECK(report->folders.at(2).offline);
    CHECK(report->messages.size() == 2);
    CHECK(contains(report->messages, gone.string() + ": offline: "));
    CHECK(contains(report->messages, emptied.string() + ": offline: it holds no music files, but "
                                                        "the library has 2 files in it"));

    const auto listing = ks::library::list_files(*db);
    REQUIRE(listing.has_value());
    CHECK_FALSE(file_at(*listing, "a.mp3").missing_since.has_value());
    CHECK_FALSE(file_at(*listing, "b.mp3").missing_since.has_value());
    CHECK_FALSE(file_at(*listing, "c.mp3").missing_since.has_value());
    CHECK(file_at(*listing, "d.mp3").missing_since == sys_seconds{seconds{3}});
    CHECK(scanned_at(*db, empty) == kStart);
    CHECK_FALSE(scanned_at(*db, emptied).has_value());
}

TEST_CASE("scan: a subfolder that can't be listed", "[library]") {
    if (::geteuid() == 0) {
        SKIP("root can list a folder of mode 000");
    }
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    SQLite::Database& sql = *db->connection();
    const fs::path music = dir.path() / "music";
    touch(music / "locked" / "x.mp3");
    touch(music / "open" / "y.mp3");
    REQUIRE(ks::library::add_music_folder(*db, music, kStart).has_value());
    const std::int64_t id = folder_id(sql, music);
    insert_row(sql, id, "locked/x.mp3", {}, std::nullopt);
    insert_row(sql, id, "lockedness.mp3", {}, std::nullopt);
    insert_row(sql, id, "open/y.mp3", status_of(music, "open/y.mp3"), std::nullopt);
    fs::permissions(music / "locked", fs::perms::none);

    Counting counting;
    const auto report = ks::library::scan(*db, options(), counting.connect());
    REQUIRE(report.has_value());
    CAPTURE(report->messages);
    CHECK_FALSE(report->whole);
    CHECK_FALSE(report->folders.front().offline);
    CHECK(report->messages.size() == 1);
    CHECK(contains(report->messages, (music / "locked").string() + ": can't list: "));
    CHECK(report->folders.front().counts.unchanged == 1);
    CHECK(report->folders.front().counts.missing == 1);
    CHECK_FALSE(scanned_at(*db, music).has_value());

    const auto listing = ks::library::list_files(*db);
    REQUIRE(listing.has_value());
    CHECK_FALSE(file_at(*listing, "locked/x.mp3").missing_since.has_value());
    CHECK(file_at(*listing, "lockedness.mp3").missing_since == kStart);
}

TEST_CASE("scan: a skipped name is a warning", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    auto db = ks::library::open_writer(dir.path() / "library", true);
    REQUIRE(db.has_value());
    const fs::path music = dir.path() / "music";
    touch(music / "two\nlines.mp3");
    REQUIRE(ks::library::add_music_folder(*db, music, kStart).has_value());

    std::vector<std::string> lines;
    ks::library::ScanOptions given = options();
    given.on_message = [&lines](std::string_view line) { lines.emplace_back(line); };
    Counting counting;
    const auto report = ks::library::scan(*db, given, counting.connect());
    REQUIRE(report.has_value());
    CHECK(report->whole);
    CHECK(report->folders.front().counts.skipped == 1);
    CHECK(report->folders.front().counts.found == 0);
    CHECK_FALSE(report->folders.front().offline);
    CHECK(lines == report->messages);
    REQUIRE(lines.size() == 1);
    CHECK(lines.front() == "warning: " + music.string() +
                               "/two\\x0Alines.mp3: skipped: its name has a control character");
}
