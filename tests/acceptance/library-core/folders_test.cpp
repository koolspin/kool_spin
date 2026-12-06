// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-core/spec.md: the music-folder commands
// (requirements 20 to 22), through ks-library.

#include "library_support.h"
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <optional>
#include <regex>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace ks::library_core::test;

/// A library and some music folders in a temporary directory.
struct Setup {
    TempDir dir;
    fs::path scratch = dir.path() / "scratch";
    fs::path library = dir.path() / "library";
    fs::path music = dir.path() / "music";

    Setup() {
        make_folder(scratch);
        make_folder(music);
    }

    /// `ks-library --library-dir <library> <args>`, from `cwd`.
    [[nodiscard]] Finished library_command(const std::vector<std::string>& args,
                                           const fs::path& cwd = "/") const {
        return run_library(scratch, library, args, RunOptions{.cwd = cwd, .env = {}});
    }

    /// `folder list`'s lines, requiring success.
    [[nodiscard]] std::vector<std::string> list() const {
        const Finished listed = library_command({"folder", "list"});
        CAPTURE(listed.err);
        REQUIRE(listed.status == 0);
        CHECK(listed.err.empty());
        return lines_of(listed.out);
    }
};

/// A `folder list --long` line: its time and its path, if it's valid.
struct LongLine {
    bool valid = false;
    std::chrono::sys_seconds time;
    std::string path;
};

LongLine parse_long(const std::string& line) {
    static const std::regex kLine{
        R"(([0-9]{4})-([0-9]{2})-([0-9]{2})T([0-9]{2}):([0-9]{2}):([0-9]{2})Z  (.+))"};
    std::smatch match;
    if (!std::regex_match(line, match, kLine)) {
        return {};
    }
    std::tm utc{};
    utc.tm_year = std::stoi(match.str(1)) - 1'900;
    utc.tm_mon = std::stoi(match.str(2)) - 1;
    utc.tm_mday = std::stoi(match.str(3));
    utc.tm_hour = std::stoi(match.str(4));
    utc.tm_min = std::stoi(match.str(5));
    utc.tm_sec = std::stoi(match.str(6));
    const std::time_t seconds = ::timegm(&utc);
    return LongLine{.valid = true,
                    .time = std::chrono::sys_seconds{std::chrono::seconds{seconds}},
                    .path = match.str(7)};
}

std::chrono::sys_seconds now_seconds() {
    return std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
}

} // namespace

TEST_CASE("ks-library: adding and listing folders", "[library-core]") {
    const Setup setup;
    const fs::path b = setup.music / "b";
    const fs::path a = setup.music / "a";
    const fs::path c = setup.music / "c";
    for (const fs::path& folder : {a, b, c}) {
        make_folder(folder);
    }
    const fs::path link = setup.dir.path() / "link-to-c";
    fs::create_symlink(c, link);

    std::vector<std::chrono::sys_seconds> before;
    std::vector<std::chrono::sys_seconds> after;
    const auto add = [&](const std::vector<std::string>& args, const fs::path& cwd,
                         const fs::path& canonical) {
        before.push_back(now_seconds());
        const Finished added = setup.library_command(args, cwd);
        after.push_back(now_seconds());
        CAPTURE(args, added.err);
        CHECK(added.status == 0);
        CHECK(added.out == "added " + canonical.string() + "\n");
        CHECK(added.err.empty());
    };
    // Absolute, relative, and through a link, in an order that isn't sorted.
    add({"folder", "add", b.string()}, "/", b);
    add({"folder", "add", "a"}, setup.music, a);
    add({"folder", "add", link.string()}, "/", c);

    CHECK(setup.list() == std::vector<std::string>{a.string(), b.string(), c.string()});

    const Finished long_before = setup.library_command({"folder", "list", "--long"});
    REQUIRE(long_before.status == 0);
    CHECK(long_before.err.empty());

    const Finished again = setup.library_command({"folder", "add", a.string()});
    CHECK(again.status == 0);
    CHECK(again.out == "already in the library: " + a.string() + "\n");
    CHECK(again.err.empty());
    CHECK(setup.list() == std::vector<std::string>{a.string(), b.string(), c.string()});

    // --long: the same folders in the same order, each with the time its
    // `folder add` ran; adding one again doesn't change it.
    const Finished long_after = setup.library_command({"folder", "list", "--long"});
    REQUIRE(long_after.status == 0);
    CHECK(long_after.out == long_before.out);
    const std::vector<std::string> lines = lines_of(long_after.out);
    REQUIRE(lines.size() == 3);
    const std::vector<fs::path> order{a, b, c};
    // The adds ran in the order b, a, c.
    const std::vector<std::size_t> add_index{1, 0, 2};
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const std::string& line = std::span{lines}[i];
        CAPTURE(line);
        const LongLine parsed = parse_long(line);
        REQUIRE(parsed.valid);
        CHECK(parsed.path == std::span{order}[i].string());
        const std::size_t added = std::span{add_index}[i];
        CHECK(parsed.time >= std::span{before}[added] - 1s);
        CHECK(parsed.time <= std::span{after}[added] + 1s);
    }
}

TEST_CASE("ks-library: folders refused", "[library-core]") {
    const Setup setup;
    const fs::path inner = setup.music / "inner";
    make_folder(inner / "deeper");
    const Finished first = setup.library_command({"folder", "add", inner.string()});
    REQUIRE(first.status == 0);
    const std::vector<std::string> listed = setup.list();

    const fs::path file = setup.dir.path() / "file";
    write_file(file, "x");
    std::vector<fs::path> refused{
        setup.dir.path() / "missing",
        file,
        inner / "deeper", // inside a music folder
        setup.music,      // contains one
    };
#ifndef __APPLE__
    // Linux names are bytes: neither UTF-8 nor free of control characters.
    for (const char* name : {"bad-\xff-name", "new\nline"}) {
        const fs::path odd = setup.dir.path() / name;
        make_folder(odd);
        refused.push_back(odd);
    }
#endif
    for (const fs::path& path : refused) {
        CAPTURE(path);
        const Finished result = setup.library_command({"folder", "add", path.string()});
        CHECK(result.status == 1);
        CHECK(result.out.empty());
        CHECK(all_prefixed(result.err));
    }
    CHECK(setup.list() == listed);

    // A name that only starts like a music folder's is beside it, not in it.
    const fs::path beside = setup.dir.path() / "music" / "inner2";
    make_folder(beside);
    const Finished accepted = setup.library_command({"folder", "add", beside.string()});
    CAPTURE(accepted.err);
    CHECK(accepted.status == 0);
    CHECK(setup.list() == std::vector<std::string>{inner.string(), beside.string()});
}

TEST_CASE("ks-library: removing folders", "[library-core]") {
    const Setup setup;
    const fs::path by_path = setup.music / "by-path";
    const fs::path relative = setup.music / "relative";
    const fs::path linked = setup.music / "linked";
    const fs::path deleted = setup.music / "deleted";
    for (const fs::path& folder : {by_path, relative, linked, deleted}) {
        make_folder(folder);
        REQUIRE(setup.library_command({"folder", "add", folder.string()}).status == 0);
    }
    const fs::path link = setup.dir.path() / "link";
    fs::create_symlink(linked, link);
    fs::remove(deleted);

    const auto remove = [&](const std::string& argument, const fs::path& cwd,
                            const fs::path& stored) {
        const Finished removed = setup.library_command({"folder", "remove", argument}, cwd);
        CAPTURE(argument, removed.err);
        CHECK(removed.status == 0);
        CHECK(removed.out == "removed " + stored.string() + "\n");
        CHECK(removed.err.empty());
    };
    remove(by_path.string(), "/", by_path);
    remove("relative", setup.music, relative);
    remove(link.string(), "/", linked);
    remove(deleted.string(), "/", deleted);
    CHECK(setup.list().empty());

    REQUIRE(setup.library_command({"folder", "add", by_path.string()}).status == 0);
    const Finished unknown =
        setup.library_command({"folder", "remove", (setup.music / "unknown").string()});
    CHECK(unknown.status == 1);
    CHECK(unknown.out.empty());
    CHECK(all_prefixed(unknown.err));
    CHECK(setup.list() == std::vector<std::string>{by_path.string()});
}
