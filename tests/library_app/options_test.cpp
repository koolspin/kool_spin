// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's command-line parser (specs/library-core/spec.md requirements
// 23, 24, and 26; specs/scanner/spec.md requirement 25).

#include <ks/library_app/options.h>

#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

namespace app = ks::library_app;
namespace fs = std::filesystem;

const fs::path kCwd{"/work/here"};

std::expected<app::Invocation, std::string> parse(const std::vector<std::string_view>& args) {
    return app::parse(args, kCwd);
}

} // namespace

TEST_CASE("ks-library options: usage errors", "[library_app]") {
    const std::vector<std::vector<std::string_view>> usage_errors{
        {},
        {"folder"},
        {"frobnicate"},
        {"folder", "frobnicate"},
        {"folder", "add"},
        {"folder", "add", "/music", "/music"},
        {"folder", "add", ""},
        {"folder", "remove"},
        {"folder", "remove", "/music", "/music"},
        {"folder", "remove", ""},
        {"folder", "list", "extra"},
        {"folder", "list", "--long", "--long"},
        {"folder", "add", "--long", "/music"},
        {"folder", "remove", "/music", "--long"},
        {"folder", "list", "--short"},
        {"--library-dir", "/lib", "--library-dir", "/lib", "folder", "list"},
        {"folder", "list", "--library-dir"},
        {"--library-dir"},
        {"--library-dir", "", "folder", "list"},
        {"--help", "folder", "list"},
        {"--help", "--help"},
        {"--library-dir", "/lib", "--help"},
        {"--long"},
        {"-", "folder", "list"},
        {"folder", "add", "-music"},
        {"--library-dir=/lib", "folder", "list"},
        {"folder", "list\n"},
        {"read"},
        {"read", ""},
        {"read", "a.flac", ""},
        {"read", "a.flac", "--long"},
        {"read", "a.flac", "--runtime-dir"},
        {"--runtime-dir", "", "read", "a.flac"},
        {"--runtime-dir", "/run", "--runtime-dir", "/run", "read", "a.flac"},
        {"--library-dir", "/lib", "read", "a.flac"},
        {"--runtime-dir", "/run", "folder", "list"},
        {"--runtime-dir", "/run", "--help"},
        {"scan", "--full", "--full"},
        {"--full", "--full", "scan"},
        {"scan", ""},
        {"scan", "/music", ""},
        {"scan", "--long"},
        {"scan", "--runtime-dir"},
        {"folder", "list", "--full"},
        {"folder", "add", "/music", "--full"},
        {"folder", "remove", "/music", "--full"},
        {"read", "--full", "a.flac"},
        {"--full"},
        {"--full", "--help"},
        {"--help", "scan"},
    };
    for (const std::vector<std::string_view>& args : usage_errors) {
        CAPTURE(args);
        const auto parsed = parse(args);
        REQUIRE(!parsed);
        CHECK(!parsed.error().empty());
        CHECK(parsed.error().find('\n') == std::string::npos);
    }
}

TEST_CASE("ks-library options: an unknown option's name stays on one line", "[library_app]") {
    const auto parsed = parse({"--bad\noption", "folder", "list"});
    REQUIRE(!parsed);
    CHECK(parsed.error().find('\n') == std::string::npos);
    CHECK(parsed.error().find("\\x0A") != std::string::npos);
}

TEST_CASE("ks-library options: folder commands", "[library_app]") {
    SECTION("add, relative, resolved lexically") {
        const auto parsed = parse({"folder", "add", "music/../songs/"});
        REQUIRE(parsed);
        const auto* const add = std::get_if<app::FolderAdd>(&parsed->request);
        REQUIRE(add != nullptr);
        CHECK(add->path == fs::path{"/work/here/songs/"});
        CHECK(!parsed->library_dir);
    }
    SECTION("add, absolute") {
        const auto parsed = parse({"folder", "add", "/music"});
        REQUIRE(parsed);
        const auto* const add = std::get_if<app::FolderAdd>(&parsed->request);
        REQUIRE(add != nullptr);
        CHECK(add->path == fs::path{"/music"});
    }
    SECTION("remove") {
        const auto parsed = parse({"folder", "remove", "gone"});
        REQUIRE(parsed);
        const auto* const remove = std::get_if<app::FolderRemove>(&parsed->request);
        REQUIRE(remove != nullptr);
        CHECK(remove->path == fs::path{"/work/here/gone"});
    }
    SECTION("list") {
        const auto parsed = parse({"folder", "list"});
        REQUIRE(parsed);
        const auto* const list = std::get_if<app::FolderList>(&parsed->request);
        REQUIRE(list != nullptr);
        CHECK(!list->long_format);
    }
    SECTION("list --long") {
        const auto parsed = parse({"folder", "list", "--long"});
        REQUIRE(parsed);
        const auto* const list = std::get_if<app::FolderList>(&parsed->request);
        REQUIRE(list != nullptr);
        CHECK(list->long_format);
    }
}

TEST_CASE("ks-library options: --library-dir anywhere", "[library_app]") {
    const std::vector<std::vector<std::string_view>> lines{
        {"--library-dir", "lib", "folder", "list"},
        {"folder", "--library-dir", "lib", "list"},
        {"folder", "list", "--library-dir", "lib"},
    };
    for (const std::vector<std::string_view>& args : lines) {
        CAPTURE(args);
        const auto parsed = parse(args);
        REQUIRE(parsed);
        CHECK(parsed->library_dir == std::optional<fs::path>{"/work/here/lib"});
        CHECK(std::holds_alternative<app::FolderList>(parsed->request));
    }

    const auto absolute = parse({"--library-dir", "/a/./b/..", "folder", "add", "x"});
    REQUIRE(absolute);
    CHECK(absolute->library_dir == std::optional<fs::path>{"/a/"});
}

TEST_CASE("ks-library options: --help", "[library_app]") {
    const auto parsed = parse({"--help"});
    REQUIRE(parsed);
    CHECK(std::holds_alternative<app::Help>(parsed->request));

    const std::string text = app::usage();
    CHECK(text.find("folder add") != std::string::npos);
    CHECK(text.find("folder remove") != std::string::npos);
    CHECK(text.find("folder list") != std::string::npos);
    CHECK(text.find("--long") != std::string::npos);
    CHECK(text.find("--library-dir") != std::string::npos);
    CHECK(text.find("scan [--full] [<folder>...]") != std::string::npos);
}

TEST_CASE("ks-library options: scan", "[library_app]") {
    SECTION("every folder") {
        const auto parsed = parse({"scan"});
        REQUIRE(parsed);
        const auto* const scan = std::get_if<app::ScanFolders>(&parsed->request);
        REQUIRE(scan != nullptr);
        CHECK_FALSE(scan->full);
        CHECK(scan->folders.empty());
        CHECK_FALSE(parsed->library_dir.has_value());
        CHECK_FALSE(parsed->runtime_dir.has_value());
    }
    SECTION("folders resolved as folder remove's path, in order, duplicates kept") {
        const auto parsed = parse({"scan", "music/../songs/", "/abs", "/abs"});
        REQUIRE(parsed);
        const auto* const scan = std::get_if<app::ScanFolders>(&parsed->request);
        REQUIRE(scan != nullptr);
        CHECK(scan->folders == std::vector<fs::path>{"/work/here/songs/", "/abs", "/abs"});
    }
    SECTION("--full anywhere") {
        const std::vector<std::vector<std::string_view>> lines{
            {"--full", "scan", "/music"},
            {"scan", "--full", "/music"},
            {"scan", "/music", "--full"},
        };
        for (const std::vector<std::string_view>& args : lines) {
            CAPTURE(args);
            const auto parsed = parse(args);
            REQUIRE(parsed);
            const auto* const scan = std::get_if<app::ScanFolders>(&parsed->request);
            REQUIRE(scan != nullptr);
            CHECK(scan->full);
            CHECK(scan->folders == std::vector<fs::path>{"/music"});
        }
    }
    SECTION("--library-dir and --runtime-dir") {
        const auto parsed =
            parse({"--library-dir", "lib", "scan", "--runtime-dir", "run", "--full"});
        REQUIRE(parsed);
        CHECK(parsed->library_dir == std::optional<fs::path>{"/work/here/lib"});
        CHECK(parsed->runtime_dir == std::optional<fs::path>{"/work/here/run"});
        CHECK(std::holds_alternative<app::ScanFolders>(parsed->request));
    }
    SECTION("a folder named scan is a folder") {
        const auto parsed = parse({"scan", "scan"});
        REQUIRE(parsed);
        const auto* const scan = std::get_if<app::ScanFolders>(&parsed->request);
        REQUIRE(scan != nullptr);
        CHECK(scan->folders == std::vector<fs::path>{"/work/here/scan"});
    }
}

TEST_CASE("ks-library options: read", "[library_app]") {
    const auto plain = parse({"read", "a.flac", "/music/b.mp3"});
    REQUIRE(plain.has_value());
    CHECK_FALSE(plain->runtime_dir.has_value());
    CHECK_FALSE(plain->library_dir.has_value());
    const auto* const read = std::get_if<app::ReadFiles>(&plain->request);
    REQUIRE(read != nullptr);
    // As given: that's how they're printed.
    CHECK(read->files == std::vector<std::string>{"a.flac", "/music/b.mp3"});

    const auto with_dir = parse({"read", "a.flac", "--runtime-dir", "run"});
    REQUIRE(with_dir.has_value());
    CHECK(with_dir->runtime_dir == fs::path{"/work/here/run"});
}
