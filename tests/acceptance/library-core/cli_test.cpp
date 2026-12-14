// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-core/spec.md: ks-library's command line
// (requirements 23 to 26), and its failures.

#include "library_support.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace ks::library_core::test;

} // namespace

TEST_CASE("ks-library: usage", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path home = dir.path() / "home";
    const fs::path data = dir.path() / "data";
    const fs::path library = dir.path() / "library";
    const RunOptions options{.cwd = "/",
                             .env = {{"HOME", home.string()}, {"XDG_DATA_HOME", data.string()}}};
    const std::string music = dir.path().string();

    const std::vector<std::vector<std::string>> usage_errors{
        {},
        {"folder"},
        {"frobnicate"},
        {"folder", "frobnicate"},
        {"folder", "add"},
        {"folder", "add", music, music},
        {"folder", "add", ""},
        {"folder", "remove"},
        {"folder", "remove", music, music},
        {"folder", "remove", ""},
        {"folder", "list", "extra"},
        {"folder", "list", "--long", "--long"},
        {"folder", "add", "--long", music},
        {"folder", "list", "--short"},
        {"--library-dir", library.string(), "--library-dir", library.string(), "folder", "list"},
        {"folder", "list", "--library-dir"},
        {"--library-dir"},
    };
    for (const std::vector<std::string>& args : usage_errors) {
        CAPTURE(args);
        const Finished result = run_library(scratch, args, options);
        CHECK(result.status == 2);
        CHECK(result.out.empty());
        CHECK(all_prefixed(result.err));
        CHECK(!fs::exists(home));
        CHECK(!fs::exists(data));
        CHECK(!fs::exists(library));
    }

    const Finished help = run_library(scratch, {"--help"}, options);
    CHECK(help.status == 0);
    CHECK(help.err.empty());
    CHECK(help.out.find("folder add") != std::string::npos);
    CHECK(help.out.find("--library-dir") != std::string::npos);
    CHECK(!fs::exists(home));
    CHECK(!fs::exists(data));
}

TEST_CASE("ks-library: failures", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path music = dir.path() / "music";
    const fs::path more = dir.path() / "more";
    make_folder(music);
    make_folder(more);

    SECTION("the lock held by another process") {
        const fs::path library = dir.path() / "library";
        Helper writer{scratch, {"hold", library.string(), music.string()}};
        REQUIRE(writer.printed("ready"));

        const Finished add = run_library(scratch, library, {"folder", "add", more.string()});
        CHECK(add.status == 1);
        CHECK(add.out.empty());
        CHECK(all_prefixed(add.err));
        CHECK(add.err.find(std::to_string(writer.pid())) != std::string::npos);

        const Finished list = run_library(scratch, library, {"folder", "list"});
        CHECK(list.status == 0);
        CHECK(list.out == music.string() + "\n");
    }

    SECTION("a newer database") {
        const fs::path library = dir.path() / "newer";
        make_folder(library);
        {
            SQLite::Database db{(library / "library.db").string(),
                                SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
            db.exec("PRAGMA application_id = " + std::to_string(ks::library::kApplicationId));
            db.exec("PRAGMA user_version = " + std::to_string(ks::library::kSchemaVersion + 1));
            db.exec("CREATE TABLE later (x INTEGER)");
        }
        for (const std::vector<std::string>& args :
             {std::vector<std::string>{"folder", "add", more.string()},
              std::vector<std::string>{"folder", "list"}}) {
            CAPTURE(args);
            const Finished result = run_library(scratch, library, args);
            CHECK(result.status == 1);
            CHECK(result.out.empty());
            CHECK(all_prefixed(result.err));
        }
    }

    SECTION("a library folder that others can write") {
        const fs::path library = dir.path() / "shared";
        make_folder(library);
        fs::permissions(library, fs::perms::owner_all | fs::perms::others_write);
        for (const std::vector<std::string>& args :
             {std::vector<std::string>{"folder", "add", more.string()},
              std::vector<std::string>{"folder", "list"}}) {
            CAPTURE(args);
            const Finished result = run_library(scratch, library, args);
            CHECK(result.status == 1);
            CHECK(result.out.empty());
            CHECK(all_prefixed(result.err));
            CHECK(result.err.find("write") != std::string::npos);
        }
    }
}
