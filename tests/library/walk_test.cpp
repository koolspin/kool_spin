// SPDX-License-Identifier: GPL-3.0-or-later
// Walking a music folder (specs/scanner/spec.md requirements 6, 7, 9, and
// 21), through ks::library's private walk.h.

#include "walk.h"

#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library::detail::FileStatus;
using ks::library::detail::FolderWalk;
using ks::library::detail::SkipReason;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-walk-XXXXXX").string();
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

void write_file(const fs::path& path, std::string_view contents = "music") {
    fs::create_directories(path.parent_path());
    std::ofstream out{path, std::ios::binary};
    out << contents;
}

FileStatus status_of(const fs::path& path) {
    struct stat info{};
    REQUIRE(::stat(path.c_str(), &info) == 0);
    constexpr std::int64_t kPerSecond = 1'000'000'000;
#ifdef __APPLE__
    const auto& modified = info.st_mtimespec;
    const auto& changed = info.st_ctimespec;
#else
    const auto& modified = info.st_mtim;
    const auto& changed = info.st_ctim;
#endif
    return {.size = static_cast<std::int64_t>(info.st_size),
            .mtime_ns =
                (static_cast<std::int64_t>(modified.tv_sec) * kPerSecond) + modified.tv_nsec,
            .ctime_ns = (static_cast<std::int64_t>(changed.tv_sec) * kPerSecond) + changed.tv_nsec};
}

std::vector<std::string> found_paths(const FolderWalk& walk) {
    std::vector<std::string> paths;
    paths.reserve(walk.files.size());
    for (const auto& file : walk.files) {
        paths.push_back(file.path);
    }
    return paths;
}

} // namespace

TEST_CASE("walk: music extensions") {
    using ks::library::detail::has_music_extension;
    for (const std::string_view name :
         {"a.mp3", "a.flac", "a.ogg", "a.oga", "a.opus", "a.m4a", "a.mp4", "a.wav", "a.aif",
          "a.aiff", "a.aifc", "A.MP3", "b.FlAc", "x.y.wav", "x .AIFC"}) {
        CAPTURE(name);
        CHECK(has_music_extension(name));
    }
    for (const std::string_view name :
         {".mp3", "mp3", "x.txt", "x.mp3.part", "x.mp", "x.", "x", "", "x.mp33", "xmp3"}) {
        CAPTURE(name);
        CHECK_FALSE(has_music_extension(name));
    }
}

TEST_CASE("walk: skipped names") {
    using ks::library::detail::skip_reason;
    CHECK_FALSE(skip_reason("/music", "a/b.mp3").has_value());
    CHECK_FALSE(skip_reason("/music", "caf\xC3\xA9/\xE2\x99\xAB.mp3").has_value());
    CHECK(skip_reason("/music", "a\xFF.mp3") == SkipReason::NotUtf8);
    CHECK(skip_reason("/music", "\xC0\xAF.mp3") == SkipReason::NotUtf8);     // overlong
    CHECK(skip_reason("/music", "\xED\xA0\x80.mp3") == SkipReason::NotUtf8); // surrogate
    CHECK(skip_reason("/music", "a\xC3.mp3") == SkipReason::NotUtf8);        // truncated
    CHECK(skip_reason("/music", "a\nb.mp3") == SkipReason::ControlCharacter);
    CHECK(skip_reason("/music", "a\tb.mp3") == SkipReason::ControlCharacter);
    CHECK(skip_reason("/music", "a\x7F.mp3") == SkipReason::ControlCharacter);

    // The full path is "/music/" and the relative path: the system's limit
    // in all is allowed, one more byte isn't. PATH_MAX counts the NUL.
    using ks::library::detail::kMaxFullPath;
#ifdef __APPLE__
    CHECK(kMaxFullPath == 1023);
#else
    CHECK(kMaxFullPath == 4095);
#endif
    const std::string_view root = "/music";
    const std::string longest(kMaxFullPath - root.size() - 1, 'a');
    CHECK_FALSE(skip_reason(root, longest).has_value());
    CHECK(skip_reason(root, longest + "a") == SkipReason::TooLong);
    CHECK_FALSE(skip_reason("/", std::string(kMaxFullPath - 1, 'a')).has_value());
    CHECK(skip_reason("/", std::string(kMaxFullPath, 'a')) == SkipReason::TooLong);

    CHECK_FALSE(ks::library::detail::describe(SkipReason::NotUtf8).empty());
    CHECK_FALSE(ks::library::detail::describe(SkipReason::ControlCharacter).empty());
    CHECK_FALSE(ks::library::detail::describe(SkipReason::TooLong).empty());
}

TEST_CASE("walk: which entries are found") {
    const TempDir temp;
    REQUIRE_FALSE(temp.path().empty());
    const fs::path root = temp.path() / "music";
    write_file(root / "b.mp3");
    write_file(root / "A.FLAC", "longer contents");
    write_file(root / "sub" / "deeper" / "c.opus");
    write_file(root / "x.txt");
    write_file(root / "x.mp3.part");
    write_file(root / "._x.mp3");
    write_file(root / ".hidden" / "x.mp3");
    write_file(root / ".Trashes" / "x.mp3");
    fs::create_directories(root / "folder.mp3");
    REQUIRE(::mkfifo((root / "y.mp3").c_str(), 0600) == 0);

    // Links: to a file outside, to a folder of music, in a loop, dangling.
    write_file(temp.path() / "outside" / "target.wav", "linked");
    write_file(temp.path() / "outside" / "inner.mp3");
    fs::create_symlink(temp.path() / "outside" / "target.wav", root / "link.wav");
    fs::create_symlink(temp.path() / "outside", root / "linked-folder");
    fs::create_symlink(root, root / "sub" / "loop");
    fs::create_symlink(root / "nothing.mp3", root / "dangling.mp3");
    fs::create_symlink(temp.path() / "outside", root / "folder-link.mp3");

    const auto walked = ks::library::detail::walk_folder(root);
    REQUIRE(walked.has_value());
    CHECK(found_paths(*walked) ==
          std::vector<std::string>{"A.FLAC", "b.mp3", "link.wav", "sub/deeper/c.opus"});
    CHECK(walked->skipped.empty());
    CHECK(walked->whole());

    for (const auto& file : walked->files) {
        CAPTURE(file.path);
        CHECK(file.status == status_of(root / file.path));
    }
    // A link has the status of what it points to.
    CHECK(walked->files[2].status == status_of(temp.path() / "outside" / "target.wav"));
    CHECK(walked->files[2].status.size == 6);
}

TEST_CASE("walk: links named as music that lead nowhere are ignored") {
    const TempDir temp;
    REQUIRE_FALSE(temp.path().empty());
    const fs::path root = temp.path() / "music";
    write_file(root / "ok.mp3");
    write_file(temp.path() / "outside" / "target.wav");
    fs::create_symlink("self.mp3", root / "self.mp3");
    fs::create_symlink("b.mp3", root / "a.mp3");
    fs::create_symlink("a.mp3", root / "b.mp3");
    // Through a file, as if it were a folder.
    fs::create_symlink(temp.path() / "outside" / "target.wav" / "x.mp3", root / "through.mp3");

    const auto walked = ks::library::detail::walk_folder(root);
    REQUIRE(walked.has_value());
    CHECK(found_paths(*walked) == std::vector<std::string>{"ok.mp3"});
    CHECK(walked->skipped.empty());
    CHECK(walked->unstatable.empty());
    CHECK(walked->whole());
}

TEST_CASE("walk: skipped names are listed, not statted") {
    const TempDir temp;
    REQUIRE_FALSE(temp.path().empty());
    const fs::path root = temp.path() / "music";
    write_file(root / "ok.mp3");
    write_file(root / "line\nbreak.mp3");
    write_file(root / "sub\x01" / "inside.wav");
    write_file(root / "line\nbreak.txt"); // not music, so not skipped either
#ifndef __APPLE__
    write_file(root / "bad\xFF.mp3");
#endif

    const auto walked = ks::library::detail::walk_folder(root);
    REQUIRE(walked.has_value());
    CHECK(found_paths(*walked) == std::vector<std::string>{"ok.mp3"});
    std::vector<std::string> skipped;
    skipped.reserve(walked->skipped.size());
    for (const auto& name : walked->skipped) {
        skipped.push_back(name.path);
    }
#ifdef __APPLE__
    CHECK(skipped == std::vector<std::string>{"line\nbreak.mp3", "sub\x01/inside.wav"});
#else
    CHECK(skipped ==
          std::vector<std::string>{"bad\xFF.mp3", "line\nbreak.mp3", "sub\x01/inside.wav"});
    CHECK(walked->skipped.front().reason == SkipReason::NotUtf8);
#endif
    CHECK(walked->skipped.back().reason == SkipReason::ControlCharacter);
    CHECK(walked->whole());
}

TEST_CASE("walk: a music folder that can't be opened") {
    const TempDir temp;
    REQUIRE_FALSE(temp.path().empty());
    const auto missing = ks::library::detail::walk_folder(temp.path() / "missing");
    REQUIRE_FALSE(missing.has_value());
    CHECK_FALSE(missing.error().error.empty());

    write_file(temp.path() / "file.mp3");
    const auto file = ks::library::detail::walk_folder(temp.path() / "file.mp3");
    REQUIRE_FALSE(file.has_value());
    CHECK_FALSE(file.error().error.empty());

    // An empty folder is walked whole, with nothing in it.
    fs::create_directories(temp.path() / "empty");
    const auto empty = ks::library::detail::walk_folder(temp.path() / "empty");
    REQUIRE(empty.has_value());
    CHECK(empty->files.empty());
    CHECK(empty->whole());

    // The music folder itself may be a link.
    write_file(temp.path() / "real" / "x.mp3");
    fs::create_symlink(temp.path() / "real", temp.path() / "linked");
    const auto linked = ks::library::detail::walk_folder(temp.path() / "linked");
    REQUIRE(linked.has_value());
    CHECK(found_paths(*linked) == std::vector<std::string>{"x.mp3"});
}

TEST_CASE("walk: a subfolder that can't be listed") {
    if (::geteuid() == 0) {
        SKIP("root can list a folder with mode 000");
    }
    const TempDir temp;
    REQUIRE_FALSE(temp.path().empty());
    const fs::path root = temp.path() / "music";
    write_file(root / "a" / "one.mp3");
    write_file(root / "b" / "two.mp3");
    write_file(root / "c" / "three.mp3");
    REQUIRE(::chmod((root / "b").c_str(), 0) == 0);

    const auto walked = ks::library::detail::walk_folder(root);
    REQUIRE(::chmod((root / "b").c_str(), 0700) == 0);
    REQUIRE(walked.has_value());
    CHECK(found_paths(*walked) == std::vector<std::string>{"a/one.mp3", "c/three.mp3"});
    REQUIRE(walked->unlisted.size() == 1);
    CHECK(walked->unlisted.front().path == "b");
    CHECK_FALSE(walked->unlisted.front().error.empty());
    CHECK(walked->unstatable.empty());
    CHECK_FALSE(walked->whole());
}
