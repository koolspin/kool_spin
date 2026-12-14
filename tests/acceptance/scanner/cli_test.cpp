// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/scanner/spec.md: `ks-library scan`'s command
// line (requirements 25 and 27).

#include <ks/library/files.h>

#include "library_support.h"
#include "scanner_support.h"
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace ks::scanner::test;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::run_library;
using ks::library_core::test::RunOptions;

} // namespace

TEST_CASE("ks-library scan: usage", "[ks-library][scanner]") {
    const Library lib;
    const fs::path library = lib.dir() / "unused";
    const fs::path runtime = lib.dir() / "run";
    const fs::path home = lib.dir() / "home";
    const fs::path data = lib.dir() / "data";
    const fs::path file = lib.dir() / "file.mp3";
    write_script(file, tagged("file", "audio file"));
    // A library folder made by mistake shows here, and nowhere else.
    const RunOptions at_home{.cwd = lib.dir(),
                             .env = {{"HOME", home.string()}, {"XDG_DATA_HOME", data.string()}}};

    for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
             {"--library-dir", library.string(), "scan", "--full", "--full"},
             {"--library-dir", library.string(), "folder", "list", "--full"},
             {"read", "--full", file.string()},
             {"--runtime-dir", runtime.string(), "--library-dir", library.string(), "folder",
              "list"},
             {"--library-dir", library.string(), "scan", ""},
             {"scan", "--full", "--full"},
         }) {
        CAPTURE(bad);
        const Finished result = run_library(lib.scratch(), bad, at_home);
        CHECK(result.status == 2);
        CHECK(result.out.empty());
        CHECK(lines_of(result.err).size() == 1);
        CHECK(result.err.starts_with("ks-library: "));
    }
    CHECK_FALSE(fs::exists(library));
    CHECK_FALSE(fs::exists(home));
    CHECK_FALSE(fs::exists(data));

    // --help mentions scan.
    const Finished help = run_library(lib.scratch(), {"--help"}, at_home);
    CHECK(help.status == 0);
    CHECK(help.out.contains("scan"));

    // A library with no music folders scans nothing, prints nothing, and
    // needs no kool_spin.
    const Finished empty = run_library(lib.scratch(), lib.library(),
                                       {"--runtime-dir", runtime.string(), "scan"}, at_home);
    CAPTURE(empty.err);
    CHECK(empty.status == 0);
    CHECK(empty.out.empty());
    CHECK(empty.err.empty());

    // Naming a folder that isn't in the library scans nothing.
    const fs::path music = lib.add_folder("music");
    write_script(music / "a.mp3", tagged("a", "audio a"));
    const fs::path other = lib.dir() / "other";
    make_folder(other);
    const Finished unknown = run_library(
        lib.scratch(), lib.library(),
        {"--runtime-dir", runtime.string(), "scan", music.string(), other.string()}, at_home);
    CHECK(unknown.status == 1);
    CHECK(unknown.out.empty());
    CHECK(unknown.err.starts_with("ks-library: "));
    CHECK(lib.listing().files.empty());
    CHECK_FALSE(lib.scanned_at(music).has_value());
}
