// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/library/paths.h>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <optional>
#include <string_view>

using ks::library::library_directory_path;
using Path = std::filesystem::path;

namespace {

/// The library folder under the home directory `home`, on this platform.
Path under_home(std::string_view home) {
#ifdef __APPLE__
    return Path{home} / "Library" / "Application Support" / "kool_spin";
#else
    return Path{home} / ".local" / "share" / "kool_spin";
#endif
}

} // namespace

TEST_CASE("library_directory_path: nothing to go on is no path", "[library]") {
    CHECK(!library_directory_path({}, {}, {}).has_value());
}

TEST_CASE("library_directory_path: relative or empty values count as missing", "[library]") {
    CHECK(!library_directory_path("", "", "").has_value());
    CHECK(!library_directory_path("home", "data", "account").has_value());
    CHECK(!library_directory_path("./home", "~/data", "account/x").has_value());
    CHECK(library_directory_path("rel", "rel", "/account") == under_home("/account"));
}

TEST_CASE("library_directory_path: the order of preference", "[library]") {
#ifdef __APPLE__
    // XDG_DATA_HOME isn't used on macOS.
    CHECK(library_directory_path("/home/u", "/data", "/account") == under_home("/home/u"));
    CHECK(library_directory_path({}, "/data", "/account") == under_home("/account"));
    CHECK(!library_directory_path({}, "/data", {}).has_value());
#else
    CHECK(library_directory_path("/home/u", "/data", "/account") == Path{"/data/kool_spin"});
    CHECK(library_directory_path({}, "/data", {}) == Path{"/data/kool_spin"});
    CHECK(library_directory_path("/home/u", {}, "/account") ==
          Path{"/home/u/.local/share/kool_spin"});
#endif
    CHECK(library_directory_path("/home/u", {}, "/account") == under_home("/home/u"));
    CHECK(library_directory_path({}, {}, "/account") == under_home("/account"));
}

TEST_CASE("default_library_directory_path: there is one on a test machine", "[library]") {
    const std::optional<Path> path = ks::library::default_library_directory_path();
    REQUIRE(path.has_value());
    const Path found = path.value_or(Path{});
    CHECK(found.is_absolute());
    CHECK(found.filename() == "kool_spin");
}
