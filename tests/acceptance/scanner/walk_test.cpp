// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/scanner/spec.md: which files count as music
// (requirement 6), the names that are skipped (requirement 7), and that the
// music folders are never written (requirement 8).

#include <ks/library/files.h>
#include <ks/library/scan.h>

#include "scanner_support.h"
#include <catch2/catch_test_macros.hpp>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ks::scanner::test;
using ks::library_core::test::bytes_of;

constexpr std::array<std::string_view, 11> kExtensions{
    "mp3", "flac", "ogg", "oga", "opus", "m4a", "mp4", "wav", "aif", "aiff", "aifc",
};

std::string upper(std::string_view text) {
    std::string out{text};
    std::ranges::transform(out, out.begin(),
                           [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return out;
}

/// What a test can see of an entry: its type, its modification time, and a
/// regular file's bytes.
struct Entry {
    fs::file_type type = fs::file_type::none;
    std::int64_t mtime_ns = 0;
    std::optional<std::string> bytes;

    friend bool operator==(const Entry&, const Entry&) = default;
};

/// Every entry under `root`, by path, without following symbolic links.
std::map<std::string, Entry> snapshot(const fs::path& root) {
    std::map<std::string, Entry> entries;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{root}) {
        struct stat status{};
        REQUIRE(::lstat(entry.path().c_str(), &status) == 0);
        Entry seen;
        seen.type = entry.symlink_status().type();
#ifdef __APPLE__
        seen.mtime_ns = nanoseconds(status.st_mtimespec);
#else
        seen.mtime_ns = nanoseconds(status.st_mtim);
#endif
        if (seen.type == fs::file_type::regular) {
            seen.bytes = bytes_of(entry.path());
        }
        entries.emplace(entry.path().string(), seen);
    }
    return entries;
}

/// Folders nested `depth` deep under `base`, each named `component`, with a
/// script named `name` in the deepest: made and removed through
/// descriptors, since the full path is too long for one system call.
class DeepFile {
public:
    DeepFile(fs::path base, std::string component, int depth, std::string name)
        : base_{std::move(base)}, component_{std::move(component)}, depth_{depth},
          name_{std::move(name)} {
        std::vector<int> fds = open_chain(true);
        REQUIRE(fds.size() == static_cast<std::size_t>(depth_) + 1);
        const std::string text = text_of(tagged("deep", "audio deep"));
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): openat() is variadic
        const int file = ::openat(fds.back(), name_.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
        REQUIRE(file >= 0);
        REQUIRE(::write(file, text.data(), text.size()) == static_cast<ssize_t>(text.size()));
        ::close(file);
        close_all(fds);
        full_ = base_.string();
        for (int i = 0; i < depth_; ++i) {
            full_ += "/" + component_;
        }
        full_ += "/" + name_;
    }
    DeepFile(const DeepFile&) = delete;
    DeepFile& operator=(const DeepFile&) = delete;
    DeepFile(DeepFile&&) = delete;
    DeepFile& operator=(DeepFile&&) = delete;

    ~DeepFile() {
        std::vector<int> fds = open_chain(false);
        if (fds.size() == static_cast<std::size_t>(depth_) + 1) {
            ::unlinkat(fds.back(), name_.c_str(), 0);
        }
        while (fds.size() > 1) {
            ::close(fds.back());
            fds.pop_back();
            ::unlinkat(fds.back(), component_.c_str(), AT_REMOVEDIR);
        }
        close_all(fds);
    }

    /// The full path.
    [[nodiscard]] const std::string& path() const noexcept { return full_; }

private:
    /// Descriptors for `base` and each folder down, making them if `make`.
    [[nodiscard]] std::vector<int> open_chain(bool make) const {
        std::vector<int> fds;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
        int dir = ::open(base_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir < 0) {
            return fds;
        }
        fds.push_back(dir);
        for (int i = 0; i < depth_; ++i) {
            if (make) {
                ::mkdirat(fds.back(), component_.c_str(), 0700);
            }
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): openat() is variadic
            dir = ::openat(fds.back(), component_.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            if (dir < 0) {
                break;
            }
            fds.push_back(dir);
        }
        return fds;
    }

    static void close_all(std::vector<int>& fds) {
        for (const int fd : fds) {
            ::close(fd);
        }
        fds.clear();
    }

    fs::path base_;
    std::string component_;
    int depth_;
    std::string name_;
    std::string full_;
};

} // namespace

TEST_CASE("Scanner: which files count", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    const fs::path outside = lib.dir() / "outside";
    make_folder(outside);

    std::vector<std::string> expected;
    int n = 0;
    const auto music_file = [&](const std::string& path) {
        write_script(music / path, tagged(path, "audio " + std::to_string(n++)));
    };
    for (const std::string_view extension : kExtensions) {
        const std::string lower = "lower." + std::string{extension};
        const std::string upper_case = "UPPER." + upper(extension);
        music_file(lower);
        music_file(upper_case);
        expected.push_back(lower);
        expected.push_back(upper_case);
    }
    music_file("sub/deeper/deep.flac");
    expected.emplace_back("sub/deeper/deep.flac");

    // Not music, by name.
    music_file("x.txt");
    music_file(".mp3");
    music_file("x.mp3.part");
    // Hidden, or in hidden folders.
    music_file("._x.mp3");
    music_file(".hidden/x.mp3");
    music_file(".Trashes/x.mp3");
    // Not files.
    make_folder(music / "folder.mp3");
    write_script(music / "folder.mp3" / "notes.txt", tagged("notes", "audio notes"));
    REQUIRE(::mkfifo((music / "y.mp3").c_str(), 0600) == 0);
    // Symbolic links: to a file, which counts at the link's path; to a
    // folder of music, and in a loop, which aren't followed; and dangling.
    write_script(outside / "target.mp3", tagged("target", "audio target"));
    fs::create_symlink(outside / "target.mp3", music / "link.mp3");
    expected.emplace_back("link.mp3");
    write_script(outside / "folder" / "inner.mp3", tagged("inner", "audio inner"));
    fs::create_directory_symlink(outside / "folder", music / "linked");
    fs::create_directory_symlink(".", music / "sub" / "loop");
    fs::create_symlink("nowhere.mp3", music / "dangling.mp3");
    std::ranges::sort(expected);

    const std::map<std::string, Entry> music_before = snapshot(music);
    const std::map<std::string, Entry> outside_before = snapshot(outside);

    const ks::library::ScanReport report = lib.scan(kT1);
    CHECK(report.whole);
    CHECK(report_for(report, music).counts ==
          counts(expected.size(), expected.size(), 0, 0, 0, 0, 0, 0, 0));
    const ks::library::Listing listing = lib.listing();
    CHECK(paths_in(listing, music) == expected);
    CHECK(file_at(listing, music, "link.mp3").tags == tagged("target", "audio target").tags);

    // Each was opened for reading only, without waiting, once.
    const std::vector<Ask> asks = lib.fake().asks();
    CHECK(asks.size() == expected.size());
    for (const Ask& ask : asks) {
        CAPTURE(ask.path);
        CHECK(ask.read_only);
        CHECK(ask.nonblocking);
    }

    // Nothing in the music folders, or what they link to, changed.
    CHECK(snapshot(music) == music_before);
    CHECK(snapshot(outside) == outside_before);
}

TEST_CASE("Scanner: names that are skipped", "[scanner]") {
    Library lib;
    const fs::path music = lib.add_folder("music");
    write_script(music / "ok.mp3", tagged("ok", "audio ok"));
    std::size_t skipped = 0;
#ifdef __linux__
    // Not UTF-8. macOS's file systems refuse such a name.
    write_script(music / "caf\xE9.mp3", tagged("latin1", "audio latin1"));
    ++skipped;
#endif
    write_script(music / "two\nlines.mp3", tagged("lines", "audio lines"));
    ++skipped;
    // The longest full path the system opens in one call: PATH_MAX counts
    // the terminating NUL (4,095 bytes on Linux, 1,023 on macOS). Deep in
    // one folder, a file whose full path is exactly that is found, and one
    // a byte longer is skipped. The folder's depth leaves 20 to 220 bytes
    // for the names.
    constexpr std::size_t kLongest = static_cast<std::size_t>(PATH_MAX) - 1;
    const std::string component(200, 'd');
    const std::size_t room = kLongest - music.string().size() - 1;
    const std::size_t depth = (room - 20) / (component.size() + 1);
    const std::size_t name_size = room - (depth * (component.size() + 1));
    REQUIRE(name_size >= 20);
    REQUIRE(name_size <= 220);
    const DeepFile longest{music, component, static_cast<int>(depth),
                           std::string(name_size - 4, 'e') + ".mp3"};
    const DeepFile too_long{music, component, static_cast<int>(depth),
                            std::string(name_size - 3, 'n') + ".mp3"};
    REQUIRE(longest.path().size() == kLongest);
    REQUIRE(too_long.path().size() == kLongest + 1);
    ++skipped;

    std::vector<std::string> lines;
    ks::library::ScanOptions options = Library::options(kT1);
    options.on_message = [&lines](std::string_view line) { lines.emplace_back(line); };
    const ks::library::ScanReport report = lib.scan(options);
    CHECK(report.whole);
    CHECK(report_for(report, music).counts == counts(2, 2, 0, 0, 0, 0, 0, 0, skipped));
    // Sorted by bytes: the deep folders' 'd' comes before 'o'.
    const std::string longest_path = longest.path().substr(music.string().size() + 1);
    CHECK(paths_in(lib.listing(), music) == std::vector<std::string>{longest_path, "ok.mp3"});
    CHECK(lib.fake().asks().size() == 2);
    CHECK(lines_with(report.messages, {"/" + too_long.path().substr(too_long.path().rfind('/') + 1),
                                       "skipped: "}) == 1);

    CAPTURE(report.messages);
    CHECK(lines == report.messages);
    CHECK(lines_with(report.messages, {"warning: ", "skipped: "}) == skipped);
    CHECK(lines_with(report.messages, {"two\\x0Alines.mp3", "skipped: "}) == 1);
#ifdef __linux__
    CHECK(lines_with(report.messages, {"caf\\xE9.mp3", "skipped: "}) == 1);
#endif
    for (const std::string& line : report.messages) {
        CHECK(line.find('\n') == std::string::npos);
    }
}
