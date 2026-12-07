// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-core/spec.md: the library folder
// (requirements 3 to 5).

#include <ks/library/paths.h>

#include "library_support.h"
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace ks::library_core::test;
using ks::library::library_directory_path;

/// Requirement 3, written out again: the value, if it's absolute.
std::optional<std::string_view> usable(std::optional<std::string_view> value) {
    if (value && value->starts_with('/')) {
        return value;
    }
    return std::nullopt;
}

std::optional<fs::path> expected_path(std::optional<std::string_view> home,
                                      std::optional<std::string_view> xdg_data_home,
                                      std::optional<std::string_view> account_home) {
#ifdef __APPLE__
    static_cast<void>(xdg_data_home);
    for (const auto base : {usable(home), usable(account_home)}) {
        if (base) {
            return fs::path{*base} / "Library" / "Application Support" / "kool_spin";
        }
    }
#else
    if (const auto xdg = usable(xdg_data_home)) {
        return fs::path{*xdg} / "kool_spin";
    }
    for (const auto base : {usable(home), usable(account_home)}) {
        if (base) {
            return fs::path{*base} / ".local" / "share" / "kool_spin";
        }
    }
#endif
    return std::nullopt;
}

/// Where `folder add` with no `--library-dir` puts library.db, given HOME
/// and XDG_DATA_HOME (or nothing for unset).
fs::path default_database(const fs::path& home, const std::optional<fs::path>& xdg_data_home) {
#ifdef __APPLE__
    static_cast<void>(xdg_data_home);
    return home / "Library" / "Application Support" / "kool_spin" / "library.db";
#else
    return (xdg_data_home ? *xdg_data_home / "kool_spin"
                          : home / ".local" / "share" / "kool_spin") /
           "library.db";
#endif
}

} // namespace

TEST_CASE("Library folder: the path", "[library-core]") {
    const std::array<std::optional<std::string_view>, 4> values{std::nullopt, "", "relative/path",
                                                                "/abs/olute"};
    const std::array<std::optional<std::string_view>, 4> accounts{std::nullopt, "", "rel",
                                                                  "/account"};
    for (const auto home : values) {
        for (const auto xdg : values) {
            for (const auto account : accounts) {
                CAPTURE(home.value_or("(missing)"), xdg.value_or("(missing)"),
                        account.value_or("(missing)"));
                CHECK(library_directory_path(home, xdg, account) ==
                      expected_path(home, xdg, account));
            }
        }
    }
    // The machine running the tests has a home directory.
    CHECK(ks::library::default_library_directory_path().has_value());
}

TEST_CASE("Library folder: created private, refused otherwise", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path music = dir.path() / "music";
    make_folder(music);

    SECTION("a writer creates it and its parents with mode 0700") {
        const fs::path library = dir.path() / "a" / "b" / "library";
        const Finished added = run_library(scratch, library, {"folder", "add", music.string()});
        CAPTURE(added.out, added.err);
        REQUIRE(added.status == 0);
        CHECK(fs::exists(library / "library.db"));
        for (const fs::path& folder : {dir.path() / "a", dir.path() / "a" / "b", library}) {
            CAPTURE(folder);
            CHECK(mode_of(folder) == 0700U);
        }
    }

    SECTION("a reader creates nothing, and an absent library is empty") {
        const fs::path library = dir.path() / "none";
        const Finished listed = run_library(scratch, library, {"folder", "list"});
        CHECK(listed.status == 0);
        CHECK(listed.out.empty());
        CHECK(listed.err.empty());
        CHECK(!fs::exists(library));
    }

    SECTION("a file, a folder others can write, and a dangling link are refused") {
        const fs::path file = dir.path() / "file";
        write_file(file, "not a folder\n");
        const fs::path shared = dir.path() / "shared";
        make_folder(shared);
        fs::permissions(shared, fs::perms::owner_all | fs::perms::group_all);
        const fs::path link = dir.path() / "link";
        fs::create_symlink(dir.path() / "nowhere", link);

        for (const fs::path& library : {file, shared, link}) {
            for (const std::vector<std::string>& args :
                 {std::vector<std::string>{"folder", "add", music.string()},
                  std::vector<std::string>{"folder", "list"}}) {
                CAPTURE(library, args);
                const Finished refused = run_library(scratch, library, args);
                CHECK(refused.status == 1);
                CHECK(refused.out.empty());
                CHECK(all_prefixed(refused.err));
            }
        }
        CHECK(bytes_of(file) == "not a folder\n");
        CHECK(mode_of(shared) == 0770U);
        CHECK(fs::is_empty(shared));
        CHECK(fs::is_symlink(link));
        CHECK(!fs::exists(dir.path() / "nowhere"));
    }

    SECTION("a relative --library-dir is resolved against the working directory") {
        const Finished added = run_library(
            scratch, {"--library-dir", "relative/library", "folder", "add", music.string()},
            RunOptions{.cwd = dir.path(), .env = {}});
        CAPTURE(added.out, added.err);
        CHECK(added.status == 0);
        CHECK(fs::exists(dir.path() / "relative" / "library" / "library.db"));
        const Finished listed = run_library(scratch, {"--library-dir", "library", "folder", "list"},
                                            RunOptions{.cwd = dir.path() / "relative", .env = {}});
        CHECK(listed.status == 0);
        CHECK(listed.out == music.string() + "\n");
    }

    SECTION("with no --library-dir, HOME and XDG_DATA_HOME decide") {
        const fs::path home = dir.path() / "home";
        const fs::path data = dir.path() / "data";
        const RunOptions both{.cwd = "/",
                              .env = {{"HOME", home.string()}, {"XDG_DATA_HOME", data.string()}}};
        const Finished added = run_library(scratch, {"folder", "add", music.string()}, both);
        CAPTURE(added.out, added.err);
        CHECK(added.status == 0);
        CHECK(fs::exists(default_database(home, data)));

        const fs::path other_home = dir.path() / "other-home";
        const RunOptions home_only{
            .cwd = "/", .env = {{"HOME", other_home.string()}, {"XDG_DATA_HOME", std::nullopt}}};
        const Finished again = run_library(scratch, {"folder", "add", music.string()}, home_only);
        CAPTURE(again.out, again.err);
        CHECK(again.status == 0);
        CHECK(fs::exists(default_database(other_home, std::nullopt)));
    }
}
