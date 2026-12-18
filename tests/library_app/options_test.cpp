// SPDX-License-Identifier: GPL-3.0-or-later
// ks-library's command-line parser (specs/library-core/spec.md requirements
// 23, 24, and 26; specs/scanner/spec.md requirement 25; specs/search/spec.md
// requirement 14).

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

TEST_CASE("ks-library options: search's usage errors", "[library_app]") {
    const std::string too_long(1025, 'a');
    const std::string half(512, 'a');
    const std::vector<std::vector<std::string_view>> usage_errors{
        {"search", "--limit", "0"},
        {"search", "--limit", "1001"},
        {"search", "--limit", "x"},
        {"search", "--limit", "-1"},
        {"search", "--limit", "+2"},
        {"search", "--limit", "2x"},
        {"search", "--limit", " 2"},
        {"search", "--limit", ""},
        {"search", "--limit", "99999999999999999999999"},
        {"search", "a", "--limit"},
        {"search", "--limit", "2", "--limit", "3"},
        {"search", "--limit", "2", "--limit", "2"},
        {"folder", "list", "--limit", "2"},
        {"folder", "add", "/music", "--limit", "2"},
        {"scan", "--limit", "2"},
        {"read", "a.flac", "--limit", "2"},
        {"--limit", "2"},
        {"--limit", "2", "--help"},
        {"search", "--long", "a"},
        {"search", "--full", "a"},
        {"--runtime-dir", "/run", "search", "a"},
        {"search", too_long},
        {"search", half, half},
        {"search", "\xff"},
        {"search", "a", "\xc0\x80"},
        {"search", "-a"},
    };
    for (const std::vector<std::string_view>& args : usage_errors) {
        CAPTURE(args);
        const auto parsed = parse(args);
        REQUIRE(!parsed);
        CHECK(!parsed.error().empty());
        CHECK(parsed.error().find('\n') == std::string::npos);
    }
}

TEST_CASE("ks-library options: search", "[library_app]") {
    // The request, which must be a search.
    const auto search_of = [](const std::vector<std::string_view>& args) {
        const auto parsed = parse(args);
        REQUIRE(parsed.has_value());
        const auto* const found = std::get_if<app::SearchFiles>(&parsed->request);
        REQUIRE(found != nullptr);
        return *found;
    };

    SECTION("no words: every file, the default limit") {
        const app::SearchFiles found = search_of({"search"});
        CHECK(found.query.empty());
        CHECK(found.limit == ks::library::kDefaultSearchLimit);
    }
    SECTION("the words joined with one space each, as given") {
        const app::SearchFiles found =
            search_of({"search", "daft", "artist:\"daft punk\"", "a\tb"});
        CHECK(found.query == "daft artist:\"daft punk\" a\tb");
    }
    SECTION("empty words still count") {
        const app::SearchFiles found = search_of({"search", "", "a", ""});
        CHECK(found.query == " a ");
    }
    SECTION("--limit, anywhere") {
        for (const std::vector<std::string_view>& args : std::vector<std::vector<std::string_view>>{
                 {"search", "--limit", "7", "a"},
                 {"search", "a", "--limit", "7"},
                 {"--limit", "7", "search", "a"},
                 {"search", "--limit", "007", "a"},
             }) {
            CAPTURE(args);
            const app::SearchFiles found = search_of(args);
            CHECK(found.limit == 7);
            CHECK(found.query == "a");
        }
    }
    SECTION("the limits") {
        CHECK(search_of({"search", "--limit", "1"}).limit == 1);
        CHECK(search_of({"search", "--limit", "1000"}).limit == ks::library::kMaxSearchLimit);
    }
    SECTION("the longest query") {
        const std::string first(511, 'a');
        const std::string second(512, 'b');
        CHECK(search_of({"search", first, second}).query.size() ==
              ks::library::kMaxSearchQuerySize);
    }
    SECTION("--library-dir") {
        const auto parsed = parse({"--library-dir", "lib", "search", "a"});
        REQUIRE(parsed);
        CHECK(parsed->library_dir == fs::path{"/work/here/lib"});
        CHECK(!parsed->runtime_dir);
    }
}

TEST_CASE("ks-library options: --help shows search", "[library_app]") {
    const std::string text = app::usage();
    CHECK(text.find("search [--limit <n>] [<word>...]") != std::string::npos);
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

TEST_CASE("ks-library options: analyze's usage errors", "[library_app]") {
    const std::vector<std::vector<std::string_view>> usage_errors{
        {"analyze", "--all", "--all"},
        {"--all", "analyze", "--all"},
        {"scan", "--all"},
        {"search", "--all"},
        {"folder", "list", "--all"},
        {"read", "a.flac", "--all"},
        {"--all"},
        {"--cache-dir", "/cache", "scan"},
        {"--cache-dir", "/cache", "search", "x"},
        {"--cache-dir", "/cache", "read", "a.flac"},
        {"--cache-dir", "/cache", "analyze-file", "a.flac"},
        {"--cache-dir", "/cache", "folder", "list"},
        {"--cache-dir", "/cache", "--help"},
        {"--cache-dir", "/cache", "--cache-dir", "/cache", "analyze"},
        {"--cache-dir", "", "analyze"},
        {"analyze", "--cache-dir"},
        {"analyze", ""},
        {"analyze", "/music", ""},
        {"analyze", "--long"},
        {"analyze", "--full"},
        {"analyze", "--limit", "5"},
        {"analyze", "--beats"},
        {"analyze", "--runtime-dir"},
        {"--all", "--help"},
    };
    for (const std::vector<std::string_view>& args : usage_errors) {
        CAPTURE(args);
        const auto parsed = parse(args);
        REQUIRE(!parsed);
        CHECK(!parsed.error().empty());
        CHECK(parsed.error().find('\n') == std::string::npos);
    }
}

TEST_CASE("ks-library options: analyze", "[library_app]") {
    SECTION("every folder") {
        const auto parsed = parse({"analyze"});
        REQUIRE(parsed);
        const auto* const analyze = std::get_if<app::AnalyzeTracks>(&parsed->request);
        REQUIRE(analyze != nullptr);
        CHECK_FALSE(analyze->all);
        CHECK(analyze->folders.empty());
        CHECK_FALSE(parsed->library_dir.has_value());
        CHECK_FALSE(parsed->runtime_dir.has_value());
        CHECK_FALSE(parsed->cache_dir.has_value());
    }
    SECTION("folders resolved as scan's, in order, duplicates kept") {
        const auto parsed = parse({"analyze", "music/../songs/", "/abs", "/abs"});
        REQUIRE(parsed);
        const auto* const analyze = std::get_if<app::AnalyzeTracks>(&parsed->request);
        REQUIRE(analyze != nullptr);
        CHECK(analyze->folders == std::vector<fs::path>{"/work/here/songs/", "/abs", "/abs"});
    }
    SECTION("--all anywhere") {
        const std::vector<std::vector<std::string_view>> lines{
            {"--all", "analyze", "/music"},
            {"analyze", "--all", "/music"},
            {"analyze", "/music", "--all"},
        };
        for (const std::vector<std::string_view>& args : lines) {
            CAPTURE(args);
            const auto parsed = parse(args);
            REQUIRE(parsed);
            const auto* const analyze = std::get_if<app::AnalyzeTracks>(&parsed->request);
            REQUIRE(analyze != nullptr);
            CHECK(analyze->all);
            CHECK(analyze->folders == std::vector<fs::path>{"/music"});
        }
    }
    SECTION("--library-dir, --runtime-dir, and --cache-dir, made absolute") {
        const auto parsed = parse(
            {"--library-dir", "lib", "analyze", "--runtime-dir", "run", "--cache-dir", "cache"});
        REQUIRE(parsed);
        CHECK(parsed->library_dir == std::optional<fs::path>{"/work/here/lib"});
        CHECK(parsed->runtime_dir == std::optional<fs::path>{"/work/here/run"});
        CHECK(parsed->cache_dir == std::optional<fs::path>{"/work/here/cache"});
        CHECK(std::holds_alternative<app::AnalyzeTracks>(parsed->request));
    }
    SECTION("a folder named analyze is a folder") {
        const auto parsed = parse({"analyze", "analyze"});
        REQUIRE(parsed);
        const auto* const analyze = std::get_if<app::AnalyzeTracks>(&parsed->request);
        REQUIRE(analyze != nullptr);
        CHECK(analyze->folders == std::vector<fs::path>{"/work/here/analyze"});
    }
    SECTION("--help shows it") {
        const std::string text = app::usage();
        CHECK(text.find("analyze [--all] [<folder>...]") != std::string::npos);
        CHECK(text.find("--cache-dir <path>") != std::string::npos);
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
