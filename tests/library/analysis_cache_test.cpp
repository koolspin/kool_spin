// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache's folder (specs/analysis-storage/spec.md requirement 5):
// its default path, and prepare_cache_folder().

#include <ks/library/analysis_cache.h>

#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <unistd.h>

#include <expected>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using std::nullopt;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-analysis-cache-XXXXXX").string();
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
            fs::permissions(path_, fs::perms::owner_all, fs::perm_options::add, ignored);
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

unsigned mode_of(const fs::path& path) {
    struct stat status{};
    REQUIRE(::lstat(path.c_str(), &status) == 0);
    return static_cast<unsigned>(status.st_mode) & 07777U;
}

std::optional<fs::path> path_for(std::optional<std::string_view> home,
                                 std::optional<std::string_view> xdg,
                                 std::optional<std::string_view> account) {
    return ks::library::cache_directory_path(home, xdg, account);
}

} // namespace

TEST_CASE("cache_directory_path: nothing to go on is no path", "[library]") {
    CHECK(path_for(nullopt, nullopt, nullopt) == nullopt);
}

TEST_CASE("cache_directory_path: relative or empty values count as missing", "[library]") {
    CHECK(path_for("h", "x", "a") == nullopt);
    CHECK(path_for("", "", "") == nullopt);
    CHECK(path_for("", "", "/a") == path_for(nullopt, nullopt, "/a"));
}

TEST_CASE("cache_directory_path: the order of preference", "[library]") {
#ifdef __APPLE__
    CHECK(path_for("/h", "/x", "/a") == fs::path{"/h/Library/Caches/kool_spin"});
    CHECK(path_for(nullopt, "/x", "/a") == fs::path{"/a/Library/Caches/kool_spin"});
    CHECK(path_for("h", "/x", "/a") == fs::path{"/a/Library/Caches/kool_spin"});
    CHECK(path_for(nullopt, "/x", nullopt) == nullopt);
#else
    CHECK(path_for("/h", "/x", "/a") == fs::path{"/x/kool_spin"});
    CHECK(path_for(nullopt, "/x", nullopt) == fs::path{"/x/kool_spin"});
    CHECK(path_for("/h", nullopt, "/a") == fs::path{"/h/.cache/kool_spin"});
    CHECK(path_for("/h", "x", "/a") == fs::path{"/h/.cache/kool_spin"});
    CHECK(path_for(nullopt, nullopt, "/a") == fs::path{"/a/.cache/kool_spin"});
    CHECK(path_for("h", "", "/a") == fs::path{"/a/.cache/kool_spin"});
#endif
}

TEST_CASE("default_cache_directory_path: there is one on a test machine", "[library]") {
    const std::optional<fs::path> path = ks::library::default_cache_directory_path();
    REQUIRE(path.has_value());
    const fs::path folder = path.value_or(fs::path{});
    CHECK(folder.is_absolute());
    CHECK(folder.filename() == "kool_spin");
}

TEST_CASE("prepare_cache_folder: makes the folder and its parents with mode 0700", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path folder = dir.path() / "a" / "b" / "cache";
    const std::expected<void, std::string> made = ks::library::prepare_cache_folder(folder, false);
    INFO((made ? std::string{} : made.error()));
    REQUIRE(made.has_value());
    CHECK(mode_of(folder) == 0700U);
    CHECK(mode_of(dir.path() / "a" / "b") == 0700U);
    CHECK(mode_of(dir.path() / "a") == 0700U);
    // A folder that's there is accepted, and left as it is.
    CHECK(ks::library::prepare_cache_folder(folder, true).has_value());
    CHECK(mode_of(folder) == 0700U);
}

TEST_CASE("prepare_cache_folder: a file in the folder's place is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path file = dir.path() / "file";
    std::ofstream{file} << "not a folder\n";

    const std::expected<void, std::string> named = ks::library::prepare_cache_folder(file, true);
    REQUIRE(!named.has_value());
    CHECK(named.error().starts_with("--cache-dir " + file.string() + ": "));

    const std::expected<void, std::string> found = ks::library::prepare_cache_folder(file, false);
    REQUIRE(!found.has_value());
    CHECK(found.error().starts_with("the cache folder " + file.string() + ": "));
    CHECK(fs::is_regular_file(file));
}

TEST_CASE("prepare_cache_folder: a group-writable folder is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path folder = dir.path() / "shared";
    fs::create_directory(folder);
    fs::permissions(folder, fs::perms::owner_all | fs::perms::group_all);
    REQUIRE(mode_of(folder) == 0770U);

    const std::expected<void, std::string> made = ks::library::prepare_cache_folder(folder, true);
    REQUIRE(!made.has_value());
    CHECK(made.error().starts_with("--cache-dir " + folder.string() + ": "));
    CHECK(mode_of(folder) == 0770U);
}

TEST_CASE("prepare_cache_folder: a parent that can't be written fails cleanly", "[library]") {
    if (::geteuid() == 0) {
        SKIP("root can write any folder");
    }
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path locked = dir.path() / "locked";
    fs::create_directory(locked);
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);

    const std::expected<void, std::string> made =
        ks::library::prepare_cache_folder(locked / "cache", false);
    REQUIRE(!made.has_value());
    CHECK(made.error().starts_with("the cache folder "));
    CHECK(!fs::exists(locked / "cache"));
    fs::permissions(locked, fs::perms::owner_all);
}
