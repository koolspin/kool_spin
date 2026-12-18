// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-storage/spec.md: `ks-library
// analyze`'s command line (requirements 21 and 23).

#include <ks/library/analyses.h>

#include "library_support.h"
#include "storage_support.h"
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace ks::analysis_storage::test;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::make_folder;
using ks::library_core::test::run_library;
using ks::library_core::test::RunOptions;

} // namespace

TEST_CASE("ks-library analyze: usage", "[ks-library][analysis-storage]") {
    Storage lib;
    const fs::path library = lib.dir() / "unused";
    const fs::path cache = lib.dir() / "unused-cache";
    const fs::path runtime = lib.dir() / "run";
    const fs::path home = lib.dir() / "home";
    const fs::path data = lib.dir() / "data";
    const fs::path cache_home = lib.dir() / "cache-home";
    const fs::path file = lib.dir() / "file.mp3";
    write_script(file, tagged("file", "audio file"));
    // A library or cache folder made by mistake shows here, and nowhere else.
    const RunOptions at_home{.cwd = lib.dir(),
                             .env = {{"HOME", home.string()},
                                     {"XDG_DATA_HOME", data.string()},
                                     {"XDG_CACHE_HOME", cache_home.string()}}};

    for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
             {"--library-dir", library.string(), "analyze", "--all", "--all"},
             {"--library-dir", library.string(), "scan", "--all"},
             {"--library-dir", library.string(), "--cache-dir", cache.string(), "scan"},
             {"--library-dir", library.string(), "--cache-dir", cache.string(), "search", "x"},
             {"--cache-dir", cache.string(), "read", file.string()},
             {"--cache-dir", cache.string(), "analyze-file", file.string()},
             {"--library-dir", library.string(), "--cache-dir", cache.string(), "folder", "list"},
             {"--library-dir", library.string(), "--cache-dir", cache.string(), "--cache-dir",
              cache.string(), "analyze"},
             {"--library-dir", library.string(), "--cache-dir", "", "analyze"},
             {"--library-dir", library.string(), "--cache-dir"},
             {"--library-dir", library.string(), "analyze", ""},
             {"analyze", "--all", "--all"},
         }) {
        CAPTURE(bad);
        const Finished result = run_library(lib.scratch(), bad, at_home);
        CHECK(result.status == 2);
        CHECK(result.out.empty());
        CHECK(lines_of(result.err).size() == 1);
        CHECK(result.err.starts_with("ks-library: "));
    }
    CHECK_FALSE(fs::exists(library));
    CHECK_FALSE(fs::exists(cache));
    CHECK_FALSE(fs::exists(home));
    CHECK_FALSE(fs::exists(data));
    CHECK_FALSE(fs::exists(cache_home));

    // --help mentions analyze and its options.
    const Finished help = run_library(lib.scratch(), {"--help"}, at_home);
    CHECK(help.status == 0);
    CHECK(help.out.contains("analyze [--all]"));
    CHECK(help.out.contains("--cache-dir"));

    // Naming a folder that isn't in the library analyzes nothing.
    const fs::path music = lib.add_folder("music");
    write_script(music / "a.mp3", tagged("a", "audio a"));
    REQUIRE(lib.scan(kT1).whole);
    const fs::path other = lib.dir() / "other";
    make_folder(other);
    const Finished unknown =
        run_library(lib.scratch(), lib.library(),
                    {"--runtime-dir", runtime.string(), "--cache-dir", lib.cache().string(),
                     "analyze", music.string(), other.string()},
                    at_home);
    CAPTURE(unknown.err);
    CHECK(unknown.status == 1);
    CHECK(unknown.out.empty());
    CHECK(unknown.err.starts_with("ks-library: "));
    CHECK_FALSE(unknown.err.contains("kool_spin"));
    CHECK(lib.analyses().empty());
}
