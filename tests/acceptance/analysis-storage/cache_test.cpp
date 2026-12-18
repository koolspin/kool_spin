// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-storage/spec.md: the cache folder
// (requirement 5), and a track's cache file, written, checked, and read
// (requirements 6 to 9).

#include <ks/ipc/analysis_segment.h>
#include <ks/library/analysis_cache.h>

#include "cache_checks.h"
#include "library_support.h"
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace library = ks::library;
using ks::analysis_storage::test::bytes_of;
using ks::analysis_storage::test::header_bytes;
using ks::analysis_storage::test::put;
using ks::analysis_storage::test::write_bytes;
using ks::library_core::test::bytes_of;
using ks::library_core::test::make_folder;
using ks::library_core::test::mode_of;
using ks::library_core::test::RunOptions;
using ks::library_core::test::TempDir;

/// A hash whose bytes are 0xA0, 0xA1, ... 0xAF.
constexpr std::array<std::uint8_t, 16> kHash{0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7,
                                             0xA8, 0xA9, 0xAA, 0xAB, 0xAC, 0xAD, 0xAE, 0xAF};

/// A track at 44.1 kHz of 2,000 frames, so 5 points of 441, with 3 beats.
library::CacheContents small() {
    return library::CacheContents{
        .hash = kHash,
        .hash_version = 2,
        .beats_version = 3,
        .waveform_version = 4,
        .sample_rate = 44'100,
        .frames = 2'000,
        .beats = {10, 500, 1'999},
        .points = {{.low = 1, .mid = 2, .high = 3},
                   {.low = 4, .mid = 5, .high = 6},
                   {.low = 7, .mid = 8, .high = 9},
                   {.low = 250, .mid = 251, .high = 252},
                   {.low = 0, .mid = 255, .high = 128}},
    };
}

/// The same track analyzed again: 1,000 frames, 3 points, 2 beats.
library::CacheContents smaller() {
    return library::CacheContents{
        .hash = kHash,
        .hash_version = 2,
        .beats_version = 5,
        .waveform_version = 6,
        .sample_rate = 44'100,
        .frames = 1'000,
        .beats = {0, 999},
        .points = {{.low = 9, .mid = 9, .high = 9},
                   {.low = 8, .mid = 8, .high = 8},
                   {.low = 7, .mid = 7, .high = 7}},
    };
}

/// The files in `folder` whose names end in `.tmp`, at any depth.
std::vector<fs::path> temporary_files(const fs::path& folder) {
    std::vector<fs::path> found;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{folder}) {
        if (entry.path().filename().string().ends_with(".tmp")) {
            found.push_back(entry.path());
        }
    }
    return found;
}

/// True if both check_cache_file() and read_cache_file() refuse the cache
/// file of `expected` in `folder`.
bool both_refuse(const fs::path& folder, const library::CacheHeader& expected) {
    const std::expected<void, std::string> checked = library::check_cache_file(folder, expected);
    const std::expected<library::CacheContents, std::string> read =
        library::read_cache_file(folder, expected);
    if (checked) {
        UNSCOPED_INFO("check_cache_file() accepted it");
    }
    if (read) {
        UNSCOPED_INFO("read_cache_file() accepted it");
    }
    return !checked && !read;
}

} // namespace

TEST_CASE("Analysis storage: the cache folder", "[analysis-storage]") {
    using std::nullopt;
    using Case = std::tuple<std::optional<std::string_view>, std::optional<std::string_view>,
                            std::optional<std::string_view>, std::optional<fs::path>>;

    SECTION("its default path") {
        // HOME, XDG_CACHE_HOME, the account's home, and the path.
#ifdef __APPLE__
        const std::vector<Case> cases{
            {"/h", "/x", "/a", fs::path{"/h/Library/Caches/kool_spin"}},
            {"/h", nullopt, nullopt, fs::path{"/h/Library/Caches/kool_spin"}},
            {nullopt, "/x", "/a", fs::path{"/a/Library/Caches/kool_spin"}},
            {"h", nullopt, "/a", fs::path{"/a/Library/Caches/kool_spin"}},
            {nullopt, "/x", nullopt, nullopt},
            {"h", "x", "a", nullopt},
            {nullopt, nullopt, nullopt, nullopt},
        };
#else
        const std::vector<Case> cases{
            {"/h", "/x", "/a", fs::path{"/x/kool_spin"}},
            {nullopt, "/x", nullopt, fs::path{"/x/kool_spin"}},
            {"/h", nullopt, "/a", fs::path{"/h/.cache/kool_spin"}},
            {"/h", "x", "/a", fs::path{"/h/.cache/kool_spin"}},
            {nullopt, nullopt, "/a", fs::path{"/a/.cache/kool_spin"}},
            {"h", "x", "/a", fs::path{"/a/.cache/kool_spin"}},
            {"h", "x", "a", nullopt},
            {nullopt, nullopt, nullopt, nullopt},
        };
#endif
        for (const auto& [home, xdg, account, expected] : cases) {
            CAPTURE(home.value_or("(none)"), xdg.value_or("(none)"), account.value_or("(none)"));
            CHECK(library::cache_directory_path(home, xdg, account) == expected);
        }
    }

    SECTION("made, and checked") {
        const TempDir dir;
        const fs::path folder = dir.path() / "a" / "b" / "cache";
        const std::expected<void, std::string> made = library::prepare_cache_folder(folder, true);
        if (!made) {
            FAIL("prepare_cache_folder() failed: " << made.error());
        }
        CHECK(fs::is_directory(folder));
        CHECK(mode_of(folder) == 0700U);
        CHECK(mode_of(dir.path() / "a") == 0700U);
        // Again, as it is.
        CHECK(library::prepare_cache_folder(folder, true).has_value());

        // A file, and a folder others can write.
        const fs::path file = dir.path() / "file";
        ks::library_core::test::write_file(file, "not a folder\n");
        const std::expected<void, std::string> not_folder =
            library::prepare_cache_folder(file, true);
        REQUIRE(!not_folder.has_value());
        CHECK(not_folder.error().contains("--cache-dir"));
        const fs::path open = dir.path() / "open";
        make_folder(open);
        fs::permissions(open, fs::perms::all);
        const bool refused_open = !library::prepare_cache_folder(open, true).has_value();
        CHECK(refused_open);
        CHECK(mode_of(open) == 0777U);
    }

    SECTION("ks-library analyze uses it") {
        const TempDir dir;
        const fs::path library = dir.path() / "library";
        const fs::path nowhere = dir.path() / "nowhere";
        const RunOptions home{.cwd = dir.path(),
                              .env = {{"HOME", (dir.path() / "home").string()},
                                      {"XDG_CACHE_HOME", (dir.path() / "xdg").string()}}};
        make_folder(dir.path() / "home");

        // The default: an empty library analyzes nothing, and exits 0.
        const auto run = ks::library_core::test::run_library(
            dir.path(), library, {"--runtime-dir", nowhere.string(), "analyze"}, home);
        CAPTURE(run.err);
        CHECK(run.status == 0);
        CHECK(run.out.empty());
#ifdef __APPLE__
        CHECK(fs::is_directory(dir.path() / "home" / "Library" / "Caches" / "kool_spin"));
#else
        CHECK(fs::is_directory(dir.path() / "xdg" / "kool_spin"));
#endif

        // A --cache-dir that's a file, and one that others can write.
        const fs::path file = dir.path() / "file";
        ks::library_core::test::write_file(file, "not a folder\n");
        const fs::path open = dir.path() / "open";
        make_folder(open);
        fs::permissions(open, fs::perms::all);
        for (const fs::path& bad : {file, open}) {
            CAPTURE(bad);
            const auto refused = ks::library_core::test::run_library(
                dir.path(), library,
                {"--runtime-dir", nowhere.string(), "--cache-dir", bad.string(), "analyze"}, home);
            CHECK(refused.status == 1);
            CHECK(refused.out.empty());
            CHECK(refused.err.starts_with("ks-library: "));
            CHECK(refused.err.contains("--cache-dir"));
            CHECK_FALSE(refused.err.contains("kool_spin"));
        }
        CHECK(bytes_of(file) == "not a folder\n");
    }
}

TEST_CASE("Analysis storage: a cache file", "[analysis-storage]") {
    const TempDir dir;
    const fs::path cache = dir.path() / "cache";
    REQUIRE(library::prepare_cache_folder(cache, true).has_value());
    const library::CacheContents contents = small();

    const fs::path path = library::cache_file_path(cache, kHash, 2);
    CHECK(path == cache / "analysis" / "a0" / "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf-2.ksan");
    CHECK(library::cache_file_path(cache, kHash, 17).filename() ==
          "a0a1a2a3a4a5a6a7a8a9aaabacadaeaf-17.ksan");

    const std::expected<void, std::string> written = library::write_cache_file(cache, contents);
    CAPTURE(written ? std::string{} : written.error());
    REQUIRE(written.has_value());
    CHECK(mode_of(path) == 0600U);
    CHECK(mode_of(cache / "analysis") == 0700U);
    CHECK(mode_of(cache / "analysis" / "a0") == 0700U);

    // Every byte, as requirement 7 lays them out, written here by hand.
    std::string expected{"KSAN"};
    put(expected, 1, 4);
    for (const std::uint8_t byte : kHash) {
        expected += static_cast<char>(byte);
    }
    put(expected, 2, 4);      // hash_version
    put(expected, 3, 4);      // beats_version
    put(expected, 4, 4);      // waveform_version
    put(expected, 44'100, 4); // sample_rate
    put(expected, 2'000, 8);  // frames
    put(expected, 3, 8);      // beats
    put(expected, 5, 8);      // points
    put(expected, 441, 4);    // frames_per_point
    put(expected, 0, 4);
    REQUIRE(expected.size() == library::kCacheHeaderSize);
    for (const std::uint64_t beat : {10U, 500U, 1'999U}) {
        put(expected, beat, 8);
    }
    for (const int value : {1, 2, 3, 4, 5, 6, 7, 8, 9, 250, 251, 252, 0, 255, 128}) {
        expected += static_cast<char>(value);
    }
    CHECK(expected.size() == 72 + (8 * 3) + (3 * 5));
    CHECK(bytes_of(path) == expected);
    CHECK(bytes_of(contents) == expected);

    const library::CacheHeader header = library::header_of(contents);
    CHECK(header == library::CacheHeader{.hash = kHash,
                                         .hash_version = 2,
                                         .beats_version = 3,
                                         .waveform_version = 4,
                                         .sample_rate = 44'100,
                                         .frames = 2'000,
                                         .beats = 3,
                                         .points = 5});
    CHECK(library::check_cache_file(cache, header).has_value());
    const std::expected<library::CacheContents, std::string> read =
        library::read_cache_file(cache, header);
    CAPTURE(read ? std::string{} : read.error());
    REQUIRE(read.has_value());
    CHECK(*read == contents);

    // Written again, with other values: replaced whole.
    const library::CacheContents again = smaller();
    REQUIRE(library::write_cache_file(cache, again).has_value());
    CHECK(bytes_of(path) == bytes_of(again));
    CHECK(temporary_files(cache).empty());
    CHECK_FALSE(library::check_cache_file(cache, header).has_value());
    const std::expected<library::CacheContents, std::string> reread =
        library::read_cache_file(cache, library::header_of(again));
    REQUIRE(reread.has_value());
    CHECK(*reread == again);
}

TEST_CASE("Analysis storage: cache files that don't match", "[analysis-storage]") {
    const TempDir dir;
    const fs::path cache = dir.path() / "cache";
    REQUIRE(library::prepare_cache_folder(cache, true).has_value());
    const library::CacheContents contents = small();
    const library::CacheHeader header = library::header_of(contents);
    const fs::path path = library::cache_file_path(cache, kHash, 2);
    const std::string good = bytes_of(contents);

    SECTION("missing, or a folder") {
        CHECK(both_refuse(cache, header));
        fs::create_directories(path);
        CHECK(both_refuse(cache, header));
    }

    SECTION("the wrong size") {
        REQUIRE(write_bytes(path, good.substr(0, good.size() - 1)));
        CHECK(both_refuse(cache, header));
        REQUIRE(write_bytes(path, good + '\0'));
        CHECK(both_refuse(cache, header));
        REQUIRE(write_bytes(path, good.substr(0, 40)));
        CHECK(both_refuse(cache, header));
        REQUIRE(write_bytes(path, ""));
        CHECK(both_refuse(cache, header));
    }

    SECTION("each field of its header") {
        // Each field's offset and size, and a value it doesn't have.
        const std::vector<std::tuple<std::string_view, std::size_t, std::size_t, std::uint64_t>>
            fields{
                {"magic", 0, 4, 0x4E41534C}, // "LSAN"
                {"layout version", 4, 4, 2},
                {"hash", 8, 1, 0xB0},
                {"hash, last byte", 23, 1, 0xB0},
                {"hash version", 24, 4, 3},
                {"beats version", 28, 4, 9},
                {"waveform version", 32, 4, 9},
                {"rate", 36, 4, 48'000},
                {"frames", 40, 8, 2'001},
                {"beats", 48, 8, 2},
                {"points", 56, 8, 4},
                {"frames per point", 64, 4, 440},
            };
        for (const auto& [name, offset, size, value] : fields) {
            CAPTURE(name);
            std::string bytes = good;
            std::string field;
            put(field, value, size);
            bytes.replace(offset, size, field);
            REQUIRE(bytes != good);
            REQUIRE(write_bytes(path, bytes));
            CHECK(both_refuse(cache, header));
        }
        // The good file, to show that the checks can pass.
        REQUIRE(write_bytes(path, good));
        CHECK(library::check_cache_file(cache, header).has_value());
        CHECK(library::read_cache_file(cache, header).has_value());
    }

    SECTION("what it's expected to match") {
        REQUIRE(write_bytes(path, good));
        for (int field = 0; field < 7; ++field) {
            CAPTURE(field);
            library::CacheHeader other = header;
            switch (field) {
            case 0:
                other.beats_version = 9;
                break;
            case 1:
                other.waveform_version = 9;
                break;
            case 2:
                other.sample_rate = 48'000;
                break;
            case 3:
                other.frames = 1'999;
                break;
            case 4:
                other.beats = 4;
                break;
            case 5:
                other.points = 6;
                break;
            default:
                // Another track's file at this one's path.
                std::span{other.hash}[15] = 0x00;
                REQUIRE(write_bytes(library::cache_file_path(cache, other.hash, 2), good));
                break;
            }
            CHECK(both_refuse(cache, other));
        }
    }

    SECTION("beats that don't increase, or reach the end") {
        library::CacheContents backwards = contents;
        backwards.beats = {500, 10, 1'999};
        REQUIRE(write_bytes(path, bytes_of(backwards)));
        // Only the header is checked; reading checks the beats.
        CHECK(library::check_cache_file(cache, header).has_value());
        CHECK_FALSE(library::read_cache_file(cache, header).has_value());

        library::CacheContents twice = contents;
        twice.beats = {10, 10, 1'999};
        REQUIRE(write_bytes(path, bytes_of(twice)));
        CHECK_FALSE(library::read_cache_file(cache, header).has_value());

        library::CacheContents past = contents;
        past.beats = {10, 500, 2'000};
        REQUIRE(write_bytes(path, bytes_of(past)));
        CHECK_FALSE(library::read_cache_file(cache, header).has_value());
    }

    SECTION("counts that would overflow") {
        // 8 x 2^61 is 2^64, which wraps to 0: a size worked out without
        // checking would be the file's.
        library::CacheHeader huge = header;
        huge.beats = std::uint64_t{1} << 61U;
        std::string bytes = header_bytes(huge, 441);
        for (const ks::ipc::WaveformPoint& point : contents.points) {
            bytes += static_cast<char>(point.low);
            bytes += static_cast<char>(point.mid);
            bytes += static_cast<char>(point.high);
        }
        REQUIRE(write_bytes(path, bytes));
        CHECK(both_refuse(cache, huge));

        // 3 x 6,148,914,691,236,517,206 is 2^64 + 2, which wraps to 2.
        library::CacheHeader points = header;
        points.beats = 0;
        points.points = 6'148'914'691'236'517'206ULL;
        REQUIRE(write_bytes(path, header_bytes(points, 441) + std::string(2, '\x01')));
        CHECK(both_refuse(cache, points));
    }
}
