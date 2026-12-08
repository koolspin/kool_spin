// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's run() and main_entry() (specs/library-core/spec.md
// requirements 4 and 20 to 27), through string streams.

#include <ks/library_app/run.h>

#include <ks/library_app/options.h>

#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using ks::library_app::FolderAdd;
using ks::library_app::FolderList;
using ks::library_app::FolderRemove;
using ks::library_app::Help;
using ks::library_app::Invocation;
using ks::library_app::kExitFailed;
using ks::library_app::kExitOk;
using ks::library_app::kExitUsage;

/// A new, empty directory, removed with everything in it at the end. Its
/// path is canonical.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-library-run-XXXXXX").string();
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

struct Result {
    int status = 0;
    std::string out;
    std::string err;
};

Result run(const Invocation& invocation) {
    std::ostringstream out;
    std::ostringstream err;
    const int status = ks::library_app::run(invocation, out, err);
    return Result{.status = status, .out = out.str(), .err = err.str()};
}

std::size_t lines(const std::string& text) {
    return static_cast<std::size_t>(std::ranges::count(text, '\n'));
}

} // namespace

TEST_CASE("ks-library run: adding, listing, and removing", "[library-app]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    const fs::path music = dir.path() / "music";
    fs::create_directory(music);

    const Result added = run({.library_dir = library, .request = FolderAdd{.path = music}});
    CHECK(added.status == kExitOk);
    CHECK(added.out == "added " + music.string() + "\n");
    CHECK(added.err.empty());

    const Result again = run({.library_dir = library, .request = FolderAdd{.path = music}});
    CHECK(again.status == kExitOk);
    CHECK(again.out == "already in the library: " + music.string() + "\n");

    const Result listed = run({.library_dir = library, .request = FolderList{}});
    CHECK(listed.status == kExitOk);
    CHECK(listed.out == music.string() + "\n");
    CHECK(listed.err.empty());

    // YYYY-MM-DDTHH:MM:SSZ, two spaces, the path.
    const Result long_list =
        run({.library_dir = library, .request = FolderList{.long_format = true}});
    CHECK(long_list.status == kExitOk);
    const std::string suffix = "  " + music.string() + "\n";
    REQUIRE(long_list.out.size() == 20 + suffix.size());
    CHECK(long_list.out.substr(20) == suffix);
    const std::string time = long_list.out.substr(0, 20);
    CHECK(time[4] == '-');
    CHECK(time[7] == '-');
    CHECK(time[10] == 'T');
    CHECK(time[13] == ':');
    CHECK(time[16] == ':');
    CHECK(time[19] == 'Z');

    const Result removed = run({.library_dir = library, .request = FolderRemove{.path = music}});
    CHECK(removed.status == kExitOk);
    CHECK(removed.out == "removed " + music.string() + "\n");

    const Result empty = run({.library_dir = library, .request = FolderList{}});
    CHECK(empty.status == kExitOk);
    CHECK(empty.out.empty());
}

TEST_CASE("ks-library run: failures are one line", "[library-app]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    SECTION("an unknown folder, with a newline in its name") {
        const Result result =
            run({.library_dir = library, .request = FolderRemove{.path = dir.path() / "a\nb"}});
        CHECK(result.status == kExitFailed);
        CHECK(result.out.empty());
        CHECK(result.err.starts_with("ks-library: "));
        CHECK(lines(result.err) == 1);
    }

    SECTION("a relative library folder") {
        const Result result = run({.library_dir = "relative", .request = FolderList{}});
        CHECK(result.status == kExitFailed);
        CHECK(result.out.empty());
        CHECK(result.err.starts_with("ks-library: "));
        CHECK(lines(result.err) == 1);
    }

    SECTION("a relative music folder") {
        const Result result =
            run({.library_dir = library, .request = FolderAdd{.path = "relative"}});
        CHECK(result.status == kExitFailed);
        CHECK(result.err.starts_with("ks-library: "));
        CHECK(!fs::exists(library));
    }

    SECTION("a library folder that's a file") {
        fs::create_directory(library);
        const fs::path file = library / "file";
        {
            std::ofstream{file} << "x";
        }
        const Result result = run({.library_dir = file, .request = FolderList{}});
        CHECK(result.status == kExitFailed);
        CHECK(result.out.empty());
        CHECK(result.err.starts_with("ks-library: "));
        CHECK(lines(result.err) == 1);
    }
}

TEST_CASE("ks-library run: a reader creates nothing", "[library-app]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    const Result result = run({.library_dir = library, .request = FolderList{}});
    CHECK(result.status == kExitOk);
    CHECK(result.out.empty());
    CHECK(result.err.empty());
    CHECK(!fs::exists(library));
}

TEST_CASE("ks-library run: help", "[library-app]") {
    const Result result = run({.library_dir = std::nullopt, .request = Help{}});
    CHECK(result.status == kExitOk);
    CHECK(result.out == ks::library_app::usage());
    CHECK(result.err.empty());
}

TEST_CASE("ks-library main_entry: a usage error", "[library-app]") {
    const std::array<const char*, 3> argv{"ks-library", "folder", "frobnicate"};
    std::ostringstream out;
    std::ostringstream err;
    const int status =
        ks::library_app::main_entry(static_cast<int>(argv.size()), argv.data(), out, err);
    CHECK(status == kExitUsage);
    CHECK(out.str().empty());
    CHECK(err.str().starts_with("ks-library: "));
    CHECK(err.str().find("--help") != std::string::npos);
    CHECK(lines(err.str()) == 1);
}
