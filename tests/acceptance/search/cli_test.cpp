// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/search/spec.md: `ks-library search`
// (requirements 14 to 16).

#include "library_support.h"
#include "search_support.h"
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library_core::test::Finished;
using ks::library_core::test::lines_of;
using ks::library_core::test::run_library;
using ks::library_core::test::RunOptions;
using ks::search::test::Row;
using ks::search::test::SearchLibrary;

} // namespace

TEST_CASE("ks-library search: output", "[ks-library][search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "House/x.mp3",
            .title = "Line\nBreak",
            .artist = "Artist\tTab",
            .album = "Album",
            .genre = "House",
            .bpm = "128",
            .key = "8A"},
        Row{.path = "y.mp3", .title = "Plain", .artist = "Artist Two"},
        Row{.path = "z.mp3", .title = "Third", .artist = "Artist Three", .genre = "Techno"},
        Row{.path = "other.mp3", .title = "Unrelated", .artist = "Nobody"},
    });
    const std::string music = lib.folder("music").string();

    const Finished found = run_library(lib.scratch(), lib.library(), {"search", "artist"});
    CAPTURE(found.err);
    CHECK(found.status == 0);
    CHECK(found.err.empty());
    CHECK(lines_of(found.out) ==
          std::vector<std::string>{
              "Artist\\x09Tab\tLine\\x0ABreak\tAlbum\tHouse\t128\t8A\t" + music + "/House/x.mp3",
              "Artist Three\tThird\t\tTechno\t\t\t" + music + "/z.mp3",
              "Artist Two\tPlain\t\t\t\t\t" + music + "/y.mp3",
          });

    // The words are joined into one query.
    const Finished joined =
        run_library(lib.scratch(), lib.library(), {"search", "artist", "title:pla"});
    CHECK(joined.status == 0);
    CHECK(lines_of(joined.out) ==
          std::vector<std::string>{"Artist Two\tPlain\t\t\t\t\t" + music + "/y.mp3"});
    const Finished phrase = run_library(lib.scratch(), lib.library(), {"search", "\"artist two\""});
    CHECK(lines_of(phrase.out).size() == 1);

    // Nothing found.
    const Finished none = run_library(lib.scratch(), lib.library(), {"search", "zzzz"});
    CHECK(none.status == 0);
    CHECK(none.out.empty());
    CHECK(none.err.empty());

    // More than the limit.
    const Finished capped =
        run_library(lib.scratch(), lib.library(), {"search", "--limit", "2", "artist"});
    CHECK(capped.status == 0);
    CHECK(lines_of(capped.out).size() == 2);
    CHECK(capped.err == "ks-library: more than 2 files match; showing the first 2\n");
    const Finished exact =
        run_library(lib.scratch(), lib.library(), {"search", "artist", "--limit", "3"});
    CHECK(exact.status == 0);
    CHECK(lines_of(exact.out).size() == 3);
    CHECK(exact.err.empty());

    // No words: every searchable file.
    const Finished everything = run_library(lib.scratch(), lib.library(), {"search"});
    CHECK(everything.status == 0);
    CHECK(lines_of(everything.out).size() == 4);

    // A library that doesn't exist.
    const fs::path nowhere = lib.dir() / "nowhere";
    const Finished empty = run_library(lib.scratch(), nowhere, {"search", "artist"});
    CHECK(empty.status == 0);
    CHECK(empty.out.empty());
    CHECK_FALSE(fs::exists(nowhere));
}

TEST_CASE("ks-library search: usage", "[ks-library][search]") {
    const SearchLibrary lib;
    const fs::path library = lib.dir() / "unused";
    const fs::path runtime = lib.dir() / "run";
    const fs::path home = lib.dir() / "home";
    const fs::path data = lib.dir() / "data";
    // A library folder made by mistake shows here, and nowhere else.
    const RunOptions at_home{.cwd = lib.dir(),
                             .env = {{"HOME", home.string()}, {"XDG_DATA_HOME", data.string()}}};
    const std::string dir = library.string();

    for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
             {"--library-dir", dir, "search", "--limit", "0", "a"},
             {"--library-dir", dir, "search", "--limit", "1001", "a"},
             {"--library-dir", dir, "search", "--limit", "x", "a"},
             {"--library-dir", dir, "search", "--limit", "-1", "a"},
             {"--library-dir", dir, "search", "--limit", "2x", "a"},
             {"--library-dir", dir, "search", "a", "--limit"},
             {"--library-dir", dir, "search", "--limit", "2", "--limit", "3", "a"},
             {"--library-dir", dir, "folder", "list", "--limit", "2"},
             {"--library-dir", dir, "scan", "--limit", "2"},
             {"--library-dir", dir, "search", "--long", "a"},
             {"--library-dir", dir, "search", "--full", "a"},
             {"--runtime-dir", runtime.string(), "--library-dir", dir, "search", "a"},
             {"--library-dir", dir, "search", std::string(1025, 'a')},
             {"--library-dir", dir, "search", std::string(512, 'a'), std::string(512, 'b')},
             {"--library-dir", dir, "search", "\xff"},
             {"search", "--limit", "0"},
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

    // At the limits.
    for (const std::vector<std::string>& good : std::vector<std::vector<std::string>>{
             {"--library-dir", dir, "search", "--limit", "1", "a"},
             {"--library-dir", dir, "search", "--limit", "1000", "a"},
             {"--library-dir", dir, "search", std::string(1024, 'a')},
             {"--library-dir", dir, "search", std::string(511, 'a'), std::string(512, 'b')},
         }) {
        CAPTURE(good);
        const Finished result = run_library(lib.scratch(), good, at_home);
        CAPTURE(result.err);
        CHECK(result.status == 0);
        CHECK(result.out.empty());
    }
    CHECK_FALSE(fs::exists(library));

    // --help mentions search.
    const Finished help = run_library(lib.scratch(), {"--help"}, at_home);
    CHECK(help.status == 0);
    CHECK(help.out.contains("search"));
    CHECK(help.out.contains("--limit"));
}
