// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache's folder (specs/analysis-storage/spec.md requirement 5):
// its default path, and prepare_cache_folder().

#include <ks/library/analysis_cache.h>

#include <catch2/catch_test_macros.hpp>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace fs = std::filesystem;
using std::nullopt;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-analysis-cache-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = name;
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::permissions(path_, fs::perms::owner_all, fs::perm_options::add, ignored);
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

unsigned mode_of(const fs::path& path) {
    struct stat status{};
    REQUIRE(::lstat(path.c_str(), &status) == 0);
    return static_cast<unsigned>(status.st_mode) & 07777U;
}

/// Every byte of the file at `path`.
std::string bytes_of(const fs::path& path) {
    std::ifstream in{path, std::ios::binary};
    return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
}

/// Appends the `size` low bytes of `value`, little-endian.
void put(std::string& out, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        out += static_cast<char>((value >> (8U * i)) & 0xFFU);
    }
}

/// The files under `folder` whose names end in `.tmp`.
int temporary_files(const fs::path& folder) {
    int count = 0;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{folder}) {
        if (entry.path().filename().string().ends_with(".tmp")) {
            ++count;
        }
    }
    return count;
}

constexpr std::array<std::uint8_t, 16> kHash{0x0F, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70,
                                             0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0, 0xFF};

/// A track at 48 kHz of 900 frames: 2 points of 480, and 2 beats.
ks::library::CacheContents tiny() {
    return ks::library::CacheContents{
        .hash = kHash,
        .hash_version = 7,
        .beats_version = 1,
        .waveform_version = 2,
        .sample_rate = 48'000,
        .frames = 900,
        .beats = {0, 0x0102030405060708ULL},
        .points = {{.low = 1, .mid = 2, .high = 3}, {.low = 255, .mid = 0, .high = 128}},
    };
}

std::optional<fs::path> path_for(std::optional<std::string_view> home,
                                 std::optional<std::string_view> xdg,
                                 std::optional<std::string_view> account) {
    return ks::library::cache_directory_path(home, xdg, account);
}

} // namespace

TEST_CASE("cache_directory_path: nothing to go on is no path", "[library]") {
    CHECK(path_for(nullopt, nullopt, nullopt) == nullopt);
}

TEST_CASE("cache_directory_path: relative or empty values count as missing", "[library]") {
    CHECK(path_for("h", "x", "a") == nullopt);
    CHECK(path_for("", "", "") == nullopt);
    CHECK(path_for("", "", "/a") == path_for(nullopt, nullopt, "/a"));
}

TEST_CASE("cache_directory_path: the order of preference", "[library]") {
#ifdef __APPLE__
    CHECK(path_for("/h", "/x", "/a") == fs::path{"/h/Library/Caches/kool_spin"});
    CHECK(path_for(nullopt, "/x", "/a") == fs::path{"/a/Library/Caches/kool_spin"});
    CHECK(path_for("h", "/x", "/a") == fs::path{"/a/Library/Caches/kool_spin"});
    CHECK(path_for(nullopt, "/x", nullopt) == nullopt);
#else
    CHECK(path_for("/h", "/x", "/a") == fs::path{"/x/kool_spin"});
    CHECK(path_for(nullopt, "/x", nullopt) == fs::path{"/x/kool_spin"});
    CHECK(path_for("/h", nullopt, "/a") == fs::path{"/h/.cache/kool_spin"});
    CHECK(path_for("/h", "x", "/a") == fs::path{"/h/.cache/kool_spin"});
    CHECK(path_for(nullopt, nullopt, "/a") == fs::path{"/a/.cache/kool_spin"});
    CHECK(path_for("h", "", "/a") == fs::path{"/a/.cache/kool_spin"});
#endif
}

TEST_CASE("default_cache_directory_path: there is one on a test machine", "[library]") {
    const std::optional<fs::path> path = ks::library::default_cache_directory_path();
    REQUIRE(path.has_value());
    const fs::path folder = path.value_or(fs::path{});
    CHECK(folder.is_absolute());
    CHECK(folder.filename() == "kool_spin");
}

TEST_CASE("prepare_cache_folder: makes the folder and its parents with mode 0700", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path folder = dir.path() / "a" / "b" / "cache";
    const std::expected<void, std::string> made = ks::library::prepare_cache_folder(folder, false);
    INFO((made ? std::string{} : made.error()));
    REQUIRE(made.has_value());
    CHECK(mode_of(folder) == 0700U);
    CHECK(mode_of(dir.path() / "a" / "b") == 0700U);
    CHECK(mode_of(dir.path() / "a") == 0700U);
    // A folder that's there is accepted, and left as it is.
    CHECK(ks::library::prepare_cache_folder(folder, true).has_value());
    CHECK(mode_of(folder) == 0700U);
}

TEST_CASE("prepare_cache_folder: a file in the folder's place is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path file = dir.path() / "file";
    std::ofstream{file} << "not a folder\n";

    const std::expected<void, std::string> named = ks::library::prepare_cache_folder(file, true);
    REQUIRE(!named.has_value());
    CHECK(named.error().starts_with("--cache-dir " + file.string() + ": "));

    const std::expected<void, std::string> found = ks::library::prepare_cache_folder(file, false);
    REQUIRE(!found.has_value());
    CHECK(found.error().starts_with("the cache folder " + file.string() + ": "));
    CHECK(fs::is_regular_file(file));
}

TEST_CASE("prepare_cache_folder: a group-writable folder is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path folder = dir.path() / "shared";
    fs::create_directory(folder);
    fs::permissions(folder, fs::perms::owner_all | fs::perms::group_all);
    REQUIRE(mode_of(folder) == 0770U);

    const std::expected<void, std::string> made = ks::library::prepare_cache_folder(folder, true);
    REQUIRE(!made.has_value());
    CHECK(made.error().starts_with("--cache-dir " + folder.string() + ": "));
    CHECK(mode_of(folder) == 0770U);
}

TEST_CASE("prepare_cache_folder: a parent that can't be written fails cleanly", "[library]") {
    if (::geteuid() == 0) {
        SKIP("root can write any folder");
    }
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path locked = dir.path() / "locked";
    fs::create_directory(locked);
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);

    const std::expected<void, std::string> made =
        ks::library::prepare_cache_folder(locked / "cache", false);
    REQUIRE(!made.has_value());
    CHECK(made.error().starts_with("the cache folder "));
    CHECK(!fs::exists(locked / "cache"));
    fs::permissions(locked, fs::perms::owner_all);
}

TEST_CASE("cache_file_path: the hash's digits in order, sharded by the first two", "[library]") {
    const fs::path folder{"/c"};
    CHECK(ks::library::cache_file_path(folder, kHash, 7) ==
          fs::path{"/c/analysis/0f/0f102030405060708090a0b0c0d0e0ff-7.ksan"});
    CHECK(ks::library::cache_file_path(folder, {}, 4'294'967'295U) ==
          fs::path{"/c/analysis/00/00000000000000000000000000000000-4294967295.ksan"});
}

TEST_CASE("header_of: the contents' values, and their counts", "[library]") {
    const ks::library::CacheHeader header = ks::library::header_of(tiny());
    CHECK(header == ks::library::CacheHeader{.hash = kHash,
                                             .hash_version = 7,
                                             .beats_version = 1,
                                             .waveform_version = 2,
                                             .sample_rate = 48'000,
                                             .frames = 900,
                                             .beats = 2,
                                             .points = 2});
}

TEST_CASE("write_cache_file: the layout, the modes, and no temporary file", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path cache = dir.path() / "cache";
    REQUIRE(ks::library::prepare_cache_folder(cache, false).has_value());

    const std::expected<void, std::string> written = ks::library::write_cache_file(cache, tiny());
    INFO((written ? std::string{} : written.error()));
    REQUIRE(written.has_value());
    const fs::path path = ks::library::cache_file_path(cache, kHash, 7);
    CHECK(mode_of(path) == 0600U);
    CHECK(mode_of(cache / "analysis") == 0700U);
    CHECK(mode_of(cache / "analysis" / "0f") == 0700U);
    CHECK(temporary_files(cache) == 0);

    std::string expected{"KSAN"};
    put(expected, 1, 4);
    for (const std::uint8_t byte : kHash) {
        expected += static_cast<char>(byte);
    }
    put(expected, 7, 4);
    put(expected, 1, 4);
    put(expected, 2, 4);
    put(expected, 48'000, 4);
    put(expected, 900, 8);
    put(expected, 2, 8);
    put(expected, 2, 8);
    put(expected, 480, 4);
    put(expected, 0, 4);
    REQUIRE(expected.size() == ks::library::kCacheHeaderSize);
    put(expected, 0, 8);
    expected += "\x08\x07\x06\x05\x04\x03\x02\x01";
    expected += "\x01\x02\x03\xFF";
    expected += '\0';
    expected += "\x80";
    CHECK(expected.size() == 72U + 16U + 6U);
    CHECK(bytes_of(path) == expected);
}

TEST_CASE("write_cache_file: replaces the file whole", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path cache = dir.path() / "cache";
    REQUIRE(ks::library::prepare_cache_folder(cache, false).has_value());
    REQUIRE(ks::library::write_cache_file(cache, tiny()).has_value());
    const fs::path path = ks::library::cache_file_path(cache, kHash, 7);
    const std::uintmax_t before = fs::file_size(path);

    // A stale temporary file, as a killed run leaves one, is replaced too.
    std::ofstream{fs::path{path.string() + ".tmp"}} << "left by a killed run";
    ks::library::CacheContents again = tiny();
    again.beats = {5};
    again.points.clear();
    REQUIRE(ks::library::write_cache_file(cache, again).has_value());
    CHECK(fs::file_size(path) == ks::library::kCacheHeaderSize + 8U);
    CHECK(fs::file_size(path) != before);
    CHECK(temporary_files(cache) == 0);
    CHECK(mode_of(path) == 0600U);
}

TEST_CASE("write_cache_file: a folder that can't be written fails cleanly", "[library]") {
    if (::geteuid() == 0) {
        SKIP("root can write any folder");
    }
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path cache = dir.path() / "cache";
    REQUIRE(ks::library::prepare_cache_folder(cache, false).has_value());
    REQUIRE(ks::library::write_cache_file(cache, tiny()).has_value());
    const fs::path shard = cache / "analysis" / "0f";
    fs::permissions(shard, fs::perms::owner_read | fs::perms::owner_exec);

    ks::library::CacheContents other = tiny();
    other.hash_version = 8;
    const std::expected<void, std::string> written = ks::library::write_cache_file(cache, other);
    REQUIRE(!written.has_value());
    CHECK(!written.error().empty());
    CHECK(!written.error().contains('\n'));
    CHECK(!fs::exists(ks::library::cache_file_path(cache, kHash, 8)));
    CHECK(fs::exists(ks::library::cache_file_path(cache, kHash, 7)));
    fs::permissions(shard, fs::perms::owner_all);
    CHECK(temporary_files(cache) == 0);

    // The cache folder itself, so that analysis/ can't be made.
    const fs::path locked = dir.path() / "locked";
    REQUIRE(ks::library::prepare_cache_folder(locked, false).has_value());
    fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);
    CHECK(!ks::library::write_cache_file(locked, tiny()).has_value());
    CHECK(!fs::exists(locked / "analysis"));
    fs::permissions(locked, fs::perms::owner_all);
}

namespace {

/// tiny() with beats that a reader accepts.
ks::library::CacheContents readable() {
    ks::library::CacheContents contents = tiny();
    contents.beats = {0, 899};
    return contents;
}

/// Replaces the file at `path` with `bytes`.
void overwrite(const fs::path& path, const std::string& bytes) {
    fs::remove(path);
    std::ofstream out{path, std::ios::binary};
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out);
}

/// Whether check_cache_file() and read_cache_file() both refuse `expected`'s
/// file, each with a message naming it.
bool both_refuse(const fs::path& cache, const ks::library::CacheHeader& expected) {
    const std::string name =
        ks::library::cache_file_path(cache, expected.hash, expected.hash_version).string();
    const std::expected<void, std::string> checked = ks::library::check_cache_file(cache, expected);
    const std::expected<ks::library::CacheContents, std::string> read =
        ks::library::read_cache_file(cache, expected);
    return !checked && !read && checked.error().starts_with(name) &&
           read.error().starts_with(name) && !checked.error().contains('\n');
}

} // namespace

TEST_CASE("read_cache_file: gives back what was written", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path cache = dir.path() / "cache";
    REQUIRE(ks::library::prepare_cache_folder(cache, false).has_value());
    REQUIRE(ks::library::write_cache_file(cache, readable()).has_value());
    const ks::library::CacheHeader header = ks::library::header_of(readable());

    CHECK(ks::library::check_cache_file(cache, header).has_value());
    const std::expected<ks::library::CacheContents, std::string> read =
        ks::library::read_cache_file(cache, header);
    INFO((read ? std::string{} : read.error()));
    REQUIRE(read.has_value());
    CHECK(*read == readable());

    // No beats and no points: a track too short for either.
    ks::library::CacheContents empty = readable();
    empty.frames = 0;
    empty.beats.clear();
    empty.points.clear();
    REQUIRE(ks::library::write_cache_file(cache, empty).has_value());
    const ks::library::CacheHeader empty_header = ks::library::header_of(empty);
    CHECK(ks::library::check_cache_file(cache, empty_header).has_value());
    const std::expected<ks::library::CacheContents, std::string> reread =
        ks::library::read_cache_file(cache, empty_header);
    REQUIRE(reread.has_value());
    CHECK(*reread == empty);
}

TEST_CASE("check_cache_file: what isn't a matching file is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path cache = dir.path() / "cache";
    REQUIRE(ks::library::prepare_cache_folder(cache, false).has_value());
    const ks::library::CacheHeader header = ks::library::header_of(readable());
    const fs::path path = ks::library::cache_file_path(cache, kHash, 7);

    SECTION("missing") {
        CHECK(both_refuse(cache, header));
    }
    SECTION("a link to a matching file") {
        REQUIRE(ks::library::write_cache_file(cache, readable()).has_value());
        fs::rename(path, dir.path() / "target");
        fs::create_symlink(dir.path() / "target", path);
        CHECK(both_refuse(cache, header));
    }
    REQUIRE(ks::library::write_cache_file(cache, readable()).has_value());
    const std::string good = bytes_of(path);
    SECTION("shorter than a header") {
        overwrite(path, good.substr(0, ks::library::kCacheHeaderSize - 1));
        CHECK(both_refuse(cache, header));
    }
    SECTION("a zero field that isn't") {
        std::string bytes = good;
        bytes[68] = '\x01';
        overwrite(path, bytes);
        CHECK(both_refuse(cache, header));
    }
    SECTION("a rate with no frames per point") {
        ks::library::CacheContents slow = readable();
        slow.sample_rate = 99;
        slow.frames = 2;
        slow.beats = {1};
        slow.points = {{}, {}};
        REQUIRE(ks::library::write_cache_file(cache, slow).has_value());
        CHECK(both_refuse(cache, ks::library::header_of(slow)));
    }
    SECTION("points that aren't the frames'") {
        ks::library::CacheContents extra = readable();
        extra.points.emplace_back();
        REQUIRE(ks::library::write_cache_file(cache, extra).has_value());
        CHECK(both_refuse(cache, ks::library::header_of(extra)));
    }
    SECTION("counts too big for the file, and wrapping") {
        ks::library::CacheHeader big = header;
        big.beats = (std::uint64_t{1} << 61U) + 2;
        CHECK(both_refuse(cache, big));
        ks::library::CacheHeader huge = header;
        huge.points = ~std::uint64_t{0};
        CHECK(both_refuse(cache, huge));
    }
}

TEST_CASE("read_cache_file: beats must increase and stay below the frames", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path cache = dir.path() / "cache";
    REQUIRE(ks::library::prepare_cache_folder(cache, false).has_value());
    for (const std::array<std::uint64_t, 2> beats :
         {std::array<std::uint64_t, 2>{5, 5}, std::array<std::uint64_t, 2>{6, 5},
          std::array<std::uint64_t, 2>{5, 900}}) {
        ks::library::CacheContents contents = readable();
        contents.beats.assign(beats.begin(), beats.end());
        REQUIRE(ks::library::write_cache_file(cache, contents).has_value());
        const ks::library::CacheHeader header = ks::library::header_of(contents);
        CHECK(ks::library::check_cache_file(cache, header).has_value());
        CHECK(!ks::library::read_cache_file(cache, header).has_value());
    }
}
