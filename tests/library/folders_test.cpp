// SPDX-License-Identifier: GPL-3.0-or-later
// Music folders (specs/library-core/spec.md requirements 20 to 22): nesting,
// names, removing, and the reader.

#include <ks/library/folders.h>

#include <ks/library/database.h>

#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <chrono>
#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library::FolderError;

/// A new, empty directory, removed with everything in it at the end. Its
/// path is canonical.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-folders-XXXXXX").string();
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
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

const std::chrono::sys_seconds kT0{std::chrono::seconds{1'796'571'000}};

/// A writer's library in `dir`, with music folders under `dir/music`.
struct Setup {
    TempDir dir;
    fs::path music = dir.path() / "music";
    std::expected<ks::library::Database, ks::library::OpenFailure> db =
        ks::library::open_writer(dir.path() / "library", true, kT0);

    Setup() { fs::create_directories(music); }

    [[nodiscard]] fs::path folder(const std::string& name) const {
        const fs::path path = music / name;
        fs::create_directories(path);
        return path;
    }

    [[nodiscard]] std::expected<ks::library::Added, ks::library::FolderFailure>
    add(const fs::path& path) {
        return ks::library::add_music_folder(*db, path, kT0);
    }

    [[nodiscard]] std::vector<std::string> paths() const {
        std::vector<std::string> out;
        const auto folders = ks::library::music_folders(*db);
        if (folders) {
            for (const ks::library::MusicFolder& folder : *folders) {
                out.push_back(folder.path);
            }
        }
        return out;
    }
};

/// The error adding `path` fails with, or nothing if it succeeds.
std::optional<FolderError> add_error(Setup& setup, const fs::path& path) {
    const auto added = setup.add(path);
    if (added) {
        return std::nullopt;
    }
    CHECK(added.error().message.find('\n') == std::string::npos);
    return added.error().error;
}

} // namespace

TEST_CASE("Music folders: nested either way, and beside", "[library]") {
    Setup setup;
    REQUIRE(setup.db.has_value());
    const fs::path inner = setup.folder("a/inner");
    REQUIRE(setup.add(inner).has_value());

    CHECK(add_error(setup, setup.folder("a/inner/deeper")) == FolderError::Nested);
    CHECK(add_error(setup, setup.folder("a")) == FolderError::Nested);
    CHECK(add_error(setup, setup.music) == FolderError::Nested);
    CHECK(add_error(setup, fs::path{"/"}) == FolderError::Nested);
    CHECK(setup.paths() == std::vector<std::string>{inner.string()});

    // Same leading characters, different components.
    const fs::path beside = setup.folder("a/inner2");
    const fs::path shorter = setup.folder("a/inn");
    CHECK(!add_error(setup, beside).has_value());
    CHECK(!add_error(setup, shorter).has_value());
    CHECK(setup.paths() ==
          std::vector<std::string>{shorter.string(), inner.string(), beside.string()});
}

TEST_CASE("Music folders: stored canonical, added once", "[library]") {
    Setup setup;
    REQUIRE(setup.db.has_value());
    const fs::path one = setup.folder("one");
    const auto added = setup.add(setup.music / "." / "one" / ".." / "one" / "");
    REQUIRE(added.has_value());
    CHECK(added->path == one.string());
    CHECK(!added->already);

    const auto again = ks::library::add_music_folder(*setup.db, one, kT0 + std::chrono::hours{1});
    REQUIRE(again.has_value());
    CHECK(again->already);
    const auto folders = ks::library::music_folders(*setup.db);
    REQUIRE(folders.has_value());
    REQUIRE(folders->size() == 1);
    CHECK(folders->front().added_at == kT0);
}

TEST_CASE("Music folders: missing and not folders", "[library]") {
    Setup setup;
    REQUIRE(setup.db.has_value());
    const fs::path file = setup.dir.path() / "file";
    std::ofstream{file} << "x";
    CHECK(add_error(setup, setup.dir.path() / "missing") == FolderError::NotFound);
    CHECK(add_error(setup, file / "below") == FolderError::NotFound);
    CHECK(add_error(setup, file) == FolderError::NotADirectory);
    const fs::path dangling = setup.dir.path() / "dangling";
    fs::create_symlink(setup.dir.path() / "nowhere", dangling);
    CHECK(add_error(setup, dangling) == FolderError::NotFound);
    CHECK(setup.paths().empty());
}

#ifndef __APPLE__
// Linux names are bytes, so every kind of bad name can be made.
TEST_CASE("Music folders: names that aren't valid UTF-8 or have control characters", "[library]") {
    Setup setup;
    REQUIRE(setup.db.has_value());
    for (const char* name : {
             "overlong-\xC0\xAF",        // '/' in two bytes
             "overlong-\xE0\x80\xAF",    // and in three
             "surrogate-\xED\xA0\x80",   // U+D800
             "too-big-\xF4\x90\x80\x80", // U+110000
             "lone-\x80",
             "cut-\xE2\x82",
             "tab-\t",
             "escape-\x1B",
             "delete-\x7F",
         }) {
        CAPTURE(name);
        CHECK(add_error(setup, setup.folder(name)) == FolderError::BadName);
    }
    CHECK(setup.paths().empty());

    // Valid UTF-8 of every length is fine.
    for (const char* name :
         {"caf\xC3\xA9", "euro-\xE2\x82\xAC", "clef-\xF0\x9D\x84\x9E", "last-\xED\x9F\xBF"}) {
        CAPTURE(name);
        CHECK(!add_error(setup, setup.folder(name)).has_value());
    }
    CHECK(setup.paths().size() == 4);
}
#endif

TEST_CASE("Music folders: removing", "[library]") {
    Setup setup;
    REQUIRE(setup.db.has_value());
    const fs::path kept = setup.folder("kept");
    const fs::path gone = setup.folder("gone");
    const fs::path linked = setup.folder("linked");
    for (const fs::path& path : {kept, gone, linked}) {
        REQUIRE(setup.add(path).has_value());
    }

    // A deleted folder is removed by its path, lexically.
    fs::remove(gone);
    const auto removed = ks::library::remove_music_folder(*setup.db, setup.music / "x/../gone/");
    REQUIRE(removed.has_value());
    CHECK(*removed == gone.string());

    // Through a link, by its canonical path.
    const fs::path link = setup.dir.path() / "link";
    fs::create_symlink(linked, link);
    const auto through = ks::library::remove_music_folder(*setup.db, link);
    REQUIRE(through.has_value());
    CHECK(*through == linked.string());

    const auto unknown = ks::library::remove_music_folder(*setup.db, setup.music / "unknown");
    REQUIRE(!unknown.has_value());
    CHECK(unknown.error().error == FolderError::NotFound);
    const auto again = ks::library::remove_music_folder(*setup.db, gone);
    REQUIRE(!again.has_value());
    CHECK(again.error().error == FolderError::NotFound);
    CHECK(setup.paths() == std::vector<std::string>{kept.string()});
}

TEST_CASE("Music folders: a reader lists, and changes nothing", "[library]") {
    Setup setup;
    REQUIRE(setup.db.has_value());
    const fs::path one = setup.folder("one");
    REQUIRE(setup.add(one).has_value());
    setup.db = std::unexpected{ks::library::OpenFailure{}};

    auto reader = ks::library::open_reader(setup.dir.path() / "library", true, kT0);
    REQUIRE(reader.has_value());
    const auto added = ks::library::add_music_folder(*reader, setup.folder("two"), kT0);
    REQUIRE(!added.has_value());
    CHECK(added.error().error == FolderError::ReadOnly);
    const auto removed = ks::library::remove_music_folder(*reader, one);
    REQUIRE(!removed.has_value());
    CHECK(removed.error().error == FolderError::ReadOnly);
    const auto folders = ks::library::music_folders(*reader);
    REQUIRE(folders.has_value());
    REQUIRE(folders->size() == 1);
    CHECK(folders->front().path == one.string());
    CHECK(folders->front().added_at == kT0);
}

TEST_CASE("Music folders: an empty library that doesn't exist yet", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const auto reader = ks::library::open_reader(dir.path() / "library", true, kT0);
    REQUIRE(reader.has_value());
    const auto folders = ks::library::music_folders(*reader);
    REQUIRE(folders.has_value());
    CHECK(folders->empty());
}
