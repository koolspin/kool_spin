// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Helpers for the acceptance tests of specs/scanner/spec.md: music folders of
// fake scripts (fake_reader.h), a library to scan them into with the fake
// reader, and what the library holds afterwards. Built on the library-core
// tests' helpers (library_support.h).

#include <ks/ipc/messages.h>
#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>
#include <ks/library/paths.h>
#include <ks/library/scan.h>

#include "fake_reader.h"
#include "library_support.h"
#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ks::scanner::test {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using library_core::test::at;
using library_core::test::kT0;
using library_core::test::make_folder;
using library_core::test::TempDir;

inline constexpr std::string_view kScannerHelperPath = KS_SCANNER_HELPER_PATH;

/// Scans' start times: a day apart, from kT0.
inline constexpr std::chrono::sys_seconds kT1 = kT0 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kT2 = kT1 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kT3 = kT2 + std::chrono::days{1};
inline constexpr std::chrono::sys_seconds kT4 = kT3 + std::chrono::days{1};

/// True once `done()` is, checked every 5 ms, or false after `timeout`.
template <typename Done>
bool eventually(Done done, std::chrono::milliseconds timeout = 10s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    for (;;) {
        if (done()) {
            return true;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(5ms);
    }
}

/// A script whose 14 tags are all `<field number>-<name>`, for the audio
/// `audio`.
inline Script tagged(const std::string& name, const std::string& audio) {
    Script script;
    script.audio = audio;
    std::size_t index = 0;
    for (std::string& tag : script.tags) {
        tag = std::to_string(index) + "-" + name;
        ++index;
    }
    return script;
}

/// Writes the script `script` at `path`, making its folder if it must.
inline void write_script(const fs::path& path, const Script& script) {
    fs::create_directories(path.parent_path());
    library_core::test::write_file(path, text_of(script));
}

/// A file's status, as requirement 9 says.
struct Status {
    std::int64_t size = 0;
    std::int64_t mtime_ns = 0;
    std::int64_t ctime_ns = 0;

    friend bool operator==(const Status&, const Status&) = default;
};

inline std::int64_t nanoseconds(const struct timespec& time) {
    return (static_cast<std::int64_t>(time.tv_sec) * 1'000'000'000) + time.tv_nsec;
}

/// The status of what `path` names, following a symbolic link.
inline Status status_of(const fs::path& path) {
    struct stat status{};
    REQUIRE(::stat(path.c_str(), &status) == 0);
#ifdef __APPLE__
    return Status{.size = status.st_size,
                  .mtime_ns = nanoseconds(status.st_mtimespec),
                  .ctime_ns = nanoseconds(status.st_ctimespec)};
#else
    return Status{.size = status.st_size,
                  .mtime_ns = nanoseconds(status.st_mtim),
                  .ctime_ns = nanoseconds(status.st_ctim)};
#endif
}

inline Status status_of(const library::File& file) {
    return Status{.size = file.size, .mtime_ns = file.mtime_ns, .ctime_ns = file.ctime_ns};
}

/// Sets the modification time of `path` to `ns`, leaving its access time.
inline void set_mtime(const fs::path& path, std::int64_t ns) {
    const std::array<struct timespec, 2> times{
        timespec{.tv_sec = 0, .tv_nsec = UTIME_OMIT},
        timespec{.tv_sec = static_cast<time_t>(ns / 1'000'000'000),
                 .tv_nsec = static_cast<long>(ns % 1'000'000'000)},
    };
    REQUIRE(::utimensat(AT_FDCWD, path.c_str(), times.data(), 0) == 0);
}

/// Does `change` to `path` until its status-change time differs from
/// `before`'s: a file system's clock may tick more coarsely than its
/// timestamps, so one change can keep the time it had.
inline void until_ctime_changes(const fs::path& path, const Status& before,
                                const std::function<void()>& change) {
    for (int attempt = 0; attempt < 200; ++attempt) {
        change();
        if (status_of(path).ctime_ns != before.ctime_ns) {
            return;
        }
        std::this_thread::sleep_for(5ms);
    }
    FAIL("the status-change time of " << path << " never changed");
}

/// Writes `script` over the file at `path`, and makes sure its status
/// differs from what it was, as a tagger's rewrite would.
inline void rewrite(const fs::path& path, const Script& script) {
    const Status before = status_of(path);
    until_ctime_changes(path, before, [&] { write_script(path, script); });
}

/// A library in a temporary directory, with music folders beside it, and a
/// fake reader to scan them with.
class Library {
public:
    Library() {
        make_folder(scratch());
        state_ = std::make_shared<FakeState>();
    }

    [[nodiscard]] const fs::path& dir() const noexcept { return dir_.path(); }
    [[nodiscard]] fs::path library() const { return dir() / "library"; }
    [[nodiscard]] fs::path database() const { return library() / library::kDatabaseName; }
    /// For the output of programs the test runs.
    [[nodiscard]] fs::path scratch() const { return dir() / "scratch"; }
    [[nodiscard]] FakeState& fake() noexcept { return *state_; }
    [[nodiscard]] std::shared_ptr<FakeState> state() const { return state_; }

    /// A new folder `name` beside the library, added to it as a music folder.
    [[nodiscard]] fs::path add_folder(const std::string& name,
                                      std::chrono::sys_seconds when = kT0) const {
        const fs::path path = dir() / name;
        make_folder(path);
        add_existing(path, when);
        return path;
    }

    /// Adds the existing folder `path` as a music folder.
    void add_existing(const fs::path& path, std::chrono::sys_seconds when = kT0) const {
        std::expected<library::Database, library::OpenFailure> db = writer(when);
        REQUIRE(library::add_music_folder(*db, path, at(when)).has_value());
    }

    /// The library, opened by a writer at `when`.
    [[nodiscard]] std::expected<library::Database, library::OpenFailure>
    writer(std::chrono::sys_seconds when = kT0) const {
        std::expected<library::Database, library::OpenFailure> db =
            library::open_writer(library(), true, at(when));
        REQUIRE(db.has_value());
        return db;
    }

    /// Options for a scan that starts at `start`, with short waits before
    /// asking again.
    [[nodiscard]] static library::ScanOptions options(std::chrono::sys_seconds start) {
        library::ScanOptions options;
        options.start = at(start);
        options.first_retry = 100ms;
        options.second_retry = 200ms;
        return options;
    }

    /// Scans with `options` and the fake reader, and returns what it did.
    library::ScanReport scan(const library::ScanOptions& options) {
        std::expected<library::Database, library::OpenFailure> db =
            writer(std::chrono::time_point_cast<std::chrono::seconds>(options.start));
        std::expected<library::ScanReport, library::ScanFailure> report =
            library::scan(*db, options, fake_connect(state_));
        CAPTURE(report ? std::string{} : report.error().message);
        REQUIRE(report.has_value());
        return std::move(*report);
    }

    /// Scans every music folder, starting at `start`.
    library::ScanReport scan(std::chrono::sys_seconds start) { return scan(options(start)); }

    /// What the library holds.
    [[nodiscard]] library::Listing listing() const {
        const std::expected<library::Database, library::OpenFailure> db =
            library::open_reader(library(), true, at(kT0));
        REQUIRE(db.has_value());
        std::expected<library::Listing, std::string> listing = library::list_files(*db);
        CAPTURE(listing ? std::string{} : listing.error());
        REQUIRE(listing.has_value());
        return std::move(*listing);
    }

    /// The music folders.
    [[nodiscard]] std::vector<library::MusicFolder> folders() const {
        const std::expected<library::Database, library::OpenFailure> db =
            library::open_reader(library(), true, at(kT0));
        REQUIRE(db.has_value());
        std::expected<std::vector<library::MusicFolder>, library::FolderFailure> folders =
            library::music_folders(*db);
        REQUIRE(folders.has_value());
        return std::move(*folders);
    }

    /// The music folder at `path`'s `scanned_at`.
    [[nodiscard]] std::optional<std::chrono::sys_seconds> scanned_at(const fs::path& path) const {
        for (const library::MusicFolder& folder : folders()) {
            if (folder.path == path.string()) {
                return folder.scanned_at;
            }
        }
        FAIL("no music folder " << path);
        return std::nullopt;
    }

private:
    TempDir dir_;
    std::shared_ptr<FakeState> state_;
};

/// The file at `path` in the music folder `folder`, if the listing has one.
inline std::optional<library::File> find_file(const library::Listing& listing,
                                              const fs::path& folder, std::string_view path) {
    const auto found = std::ranges::find_if(listing.files, [&](const library::File& file) {
        return file.folder == folder.string() && file.path == path;
    });
    if (found == listing.files.end()) {
        return std::nullopt;
    }
    return *found;
}

/// The file at `path` in `folder`, which must be there.
inline library::File file_at(const library::Listing& listing, const fs::path& folder,
                             std::string_view path) {
    const std::optional<library::File> file = find_file(listing, folder, path);
    CAPTURE(folder, path);
    REQUIRE(file.has_value());
    return file.value_or(library::File{});
}

/// The track with `id`, which must be there.
inline library::Track track_with(const library::Listing& listing, std::int64_t id) {
    const auto found = std::ranges::find_if(
        listing.tracks, [&](const library::Track& track) { return track.id == id; });
    CAPTURE(id);
    REQUIRE(found != listing.tracks.end());
    return *found;
}

/// The track of the file at `path` in `folder`, which must have one.
inline library::Track track_of(const library::Listing& listing, const fs::path& folder,
                               std::string_view path) {
    const library::File file = file_at(listing, folder, path);
    REQUIRE(file.track_id.has_value());
    return track_with(listing, file.track_id.value_or(0));
}

/// The paths of every file in `folder`, in the listing's order.
inline std::vector<std::string> paths_in(const library::Listing& listing, const fs::path& folder) {
    std::vector<std::string> paths;
    for (const library::File& file : listing.files) {
        if (file.folder == folder.string()) {
            paths.push_back(file.path);
        }
    }
    return paths;
}

/// The report for `folder`, which must be in it.
inline library::FolderReport report_for(const library::ScanReport& report, const fs::path& folder) {
    const auto found = std::ranges::find_if(
        report.folders, [&](const library::FolderReport& f) { return f.path == folder.string(); });
    CAPTURE(folder);
    REQUIRE(found != report.folders.end());
    return *found;
}

/// The counts, written out: found, then new, moved, changed, unchanged,
/// refused, unavailable, missing, and skipped.
inline library::FolderCounts counts(std::size_t found, std::size_t added, std::size_t moved,
                                    std::size_t changed, std::size_t unchanged, std::size_t refused,
                                    std::size_t unavailable, std::size_t missing,
                                    std::size_t skipped) {
    return library::FolderCounts{.found = found,
                                 .added = added,
                                 .moved = moved,
                                 .changed = changed,
                                 .unchanged = unchanged,
                                 .refused = refused,
                                 .unavailable = unavailable,
                                 .missing = missing,
                                 .skipped = skipped};
}

/// The paths that `asks` were for, sorted.
inline std::vector<std::string> asked_paths(const std::vector<Ask>& asks) {
    std::vector<std::string> paths;
    paths.reserve(asks.size());
    for (const Ask& ask : asks) {
        paths.push_back(ask.path);
    }
    std::ranges::sort(paths);
    return paths;
}

/// How many of `asks` were for `path`.
inline std::size_t asks_for(const std::vector<Ask>& asks, const fs::path& path) {
    return static_cast<std::size_t>(
        std::ranges::count_if(asks, [&](const Ask& ask) { return ask.path == path.string(); }));
}

/// How many of `messages` contain each of `parts`.
inline std::size_t lines_with(const std::vector<std::string>& messages,
                              const std::vector<std::string>& parts) {
    return static_cast<std::size_t>(std::ranges::count_if(messages, [&](const std::string& line) {
        return std::ranges::all_of(
            parts, [&](const std::string& part) { return line.find(part) != std::string::npos; });
    }));
}

/// The empty tags of a refused file.
inline std::array<std::string, ipc::kTagFieldCount> no_tags() {
    return {};
}

} // namespace ks::scanner::test
