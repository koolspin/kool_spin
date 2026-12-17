// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache (specs/analysis-storage/spec.md requirements 5 to 9).

#include <ks/library/analysis_cache.h>

#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/state_dir.h>

#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::library {

namespace {

constexpr std::string_view kDirectoryName = "kool_spin";

/// `value` as a path, if it's absolute.
std::optional<std::filesystem::path> absolute(std::optional<std::string_view> value) {
    if (!value || !value->starts_with('/')) {
        return std::nullopt;
    }
    return std::filesystem::path{*value};
}

/// The cache folder under the home directory `home`.
std::filesystem::path under_home(const std::filesystem::path& home) {
#ifdef __APPLE__
    return home / "Library" / "Caches" / kDirectoryName;
#else
    return home / ".cache" / kDirectoryName;
#endif
}

/// The variable `name`, if it's set.
std::optional<std::string_view> variable(const char* name) {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): nothing changes the environment
    const char* const value = std::getenv(name);
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::string_view{value};
}

/// The effective user's home directory in the user database.
std::optional<std::string> account_home() {
    // Entries are a few hundred bytes; the limit is for a database gone wrong.
    constexpr std::size_t kMaxEntry = std::size_t{1} << 20U;
    for (std::size_t size = 4'096; size <= kMaxEntry; size *= 2) {
        std::vector<char> buffer(size);
        struct passwd entry{};
        struct passwd* found = nullptr; // NOLINT(misc-const-correctness): getpwuid_r() sets it
        const int failed = ::getpwuid_r(::geteuid(), &entry, buffer.data(), buffer.size(), &found);
        if (failed == ERANGE) {
            continue;
        }
        if (failed != 0 || found == nullptr || found->pw_dir == nullptr) {
            return std::nullopt;
        }
        return std::string{found->pw_dir};
    }
    return std::nullopt;
}

/// The extension of a cache file being written.
constexpr std::string_view kTemporaryExtension = ".tmp";

/// What `error` (an errno value) means.
std::string error_text(int error) {
    return std::error_code{error, std::system_category()}.message();
}

/// `hash` in lower-case hexadecimal, its bytes in order.
std::string hex(const std::array<std::uint8_t, 16>& hash) {
    std::string digits;
    digits.reserve(hash.size() * 2);
    for (const std::uint8_t byte : hash) {
        digits += std::format("{:02x}", byte);
    }
    return digits;
}

/// A cache file's name, from its hash's digits and its hash version.
std::string file_name(std::string_view digits, std::uint32_t hash_version) {
    return std::format("{}-{}{}", digits, hash_version, kCacheFileExtension);
}

/// Appends the `size` low bytes of `value` to `out`, little-endian.
void put(std::string& out, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        out += static_cast<char>((value >> (8U * i)) & 0xFFU);
    }
}

/// `contents` laid out as a cache file (requirement 7).
std::string serialize(const CacheContents& contents) {
    std::string out;
    out.reserve(kCacheHeaderSize + (8 * contents.beats.size()) + (3 * contents.points.size()));
    out.append(kCacheMagic.begin(), kCacheMagic.end());
    put(out, kCacheLayoutVersion, 4);
    for (const std::uint8_t byte : contents.hash) {
        out += static_cast<char>(byte);
    }
    put(out, contents.hash_version, 4);
    put(out, contents.beats_version, 4);
    put(out, contents.waveform_version, 4);
    put(out, contents.sample_rate, 4);
    put(out, contents.frames, 8);
    put(out, contents.beats.size(), 8);
    put(out, contents.points.size(), 8);
    put(out, contents.sample_rate / ipc::kWaveformPointsPerSecond, 4);
    put(out, 0, 4);
    for (const std::uint64_t beat : contents.beats) {
        put(out, beat, 8);
    }
    for (const ipc::WaveformPoint& point : contents.points) {
        out += static_cast<char>(point.low);
        out += static_cast<char>(point.mid);
        out += static_cast<char>(point.high);
    }
    return out;
}

/// Makes the folder `name` in the folder `parent` with mode 0700, unless it's
/// there, and opens it; `path` is its path, for messages.
std::expected<ipc::Fd, std::string> make_folder_at(int parent, const std::string& name,
                                                   const std::filesystem::path& path) {
    if (::mkdirat(parent, name.c_str(), 0700) != 0 && errno != EEXIST) {
        return std::unexpected{std::format("can't make {}: {}", path.string(), error_text(errno))};
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): openat() is variadic
    ipc::Fd folder{::openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (!folder.valid()) {
        return std::unexpected{std::format("can't open {}: {}", path.string(), error_text(errno))};
    }
    return folder;
}

/// Writes all of `bytes` to `fd`, carrying on after short writes and
/// interruptions. The errno value of a failure, if one did.
std::optional<int> write_all(int fd, std::string_view bytes) {
    while (!bytes.empty()) {
        const ::ssize_t written = ::write(fd, bytes.data(), bytes.size());
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return errno;
        }
        if (written == 0) {
            return EIO;
        }
        bytes.remove_prefix(static_cast<std::size_t>(written));
    }
    return std::nullopt;
}

/// The little-endian number of `size` bytes at `offset` in `in`.
std::uint64_t get(std::span<const std::uint8_t> in, std::size_t offset, std::size_t size) {
    std::uint64_t value = 0;
    for (const std::uint8_t byte : in.subspan(offset, size) | std::views::reverse) {
        value = (value << 8U) | byte;
    }
    return value;
}

/// Reads `out.size()` bytes at `offset` in `fd`, carrying on after short
/// reads and interruptions. Why not, if it can't: an error, or the file's
/// end.
std::expected<void, std::string> read_all(int fd, std::span<std::uint8_t> out, ::off_t offset) {
    while (!out.empty()) {
        const ::ssize_t got = ::pread(fd, out.data(), out.size(), offset);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected{error_text(errno)};
        }
        if (got == 0) {
            return std::unexpected{std::string{"it ends early"}};
        }
        out = out.subspan(static_cast<std::size_t>(got));
        offset += got;
    }
    return {};
}

/// A cache file opened and checked against what it's expected to match.
struct CheckedFile {
    ipc::Fd fd;
    /// Where it is, for messages.
    std::filesystem::path path;
};

/// Opens the cache file of `expected`'s track in `folder`, and checks its
/// status and its header against `expected` (requirement 9), reading each
/// header field once and only the header. Why not, in one line.
std::expected<CheckedFile, std::string> open_checked(const std::filesystem::path& folder,
                                                     const CacheHeader& expected) {
    const std::filesystem::path path =
        cache_file_path(folder, expected.hash, expected.hash_version);
    const auto refuse = [&path](std::string_view why) {
        return std::unexpected{std::format("{}: {}", path.string(), why)};
    };
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    ipc::Fd fd{::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
    if (!fd.valid()) {
        return refuse(error_text(errno));
    }
    struct stat status{};
    if (::fstat(fd.get(), &status) != 0) {
        return refuse(error_text(errno));
    }
    if (!S_ISREG(status.st_mode)) {
        return refuse("not a regular file");
    }
    if (std::cmp_less(status.st_size, kCacheHeaderSize)) {
        return refuse("shorter than a header");
    }
    std::array<std::uint8_t, kCacheHeaderSize> bytes{};
    if (const std::expected<void, std::string> read = read_all(fd.get(), bytes, 0); !read) {
        return refuse(read.error());
    }
    const std::span<const std::uint8_t> header{bytes};
    if (!std::ranges::equal(header.first(4), kCacheMagic, [](std::uint8_t a, char b) {
            return a == static_cast<std::uint8_t>(b);
        })) {
        return refuse("not a cache file");
    }
    if (get(header, 4, 4) != kCacheLayoutVersion) {
        return refuse("another layout");
    }
    if (!std::ranges::equal(header.subspan(8, 16), expected.hash)) {
        return refuse("another track's");
    }
    const std::uint32_t frames_per_point = expected.sample_rate / ipc::kWaveformPointsPerSecond;
    if (get(header, 24, 4) != expected.hash_version ||
        get(header, 28, 4) != expected.beats_version ||
        get(header, 32, 4) != expected.waveform_version ||
        get(header, 36, 4) != expected.sample_rate || get(header, 40, 8) != expected.frames ||
        get(header, 48, 8) != expected.beats || get(header, 56, 8) != expected.points ||
        get(header, 64, 4) != frames_per_point || get(header, 68, 4) != 0) {
        return refuse("another analysis's");
    }
    // A rate below 100 has no frames per point; the points are the frames'.
    if (frames_per_point == 0 ||
        expected.points != ipc::waveform_points(expected.frames, frames_per_point)) {
        return refuse("an impossible analysis's");
    }
    // The size must be 72 + 8 x beats + 3 x points, without overflowing.
    const auto size = static_cast<std::uint64_t>(status.st_size);
    const std::uint64_t body = size - kCacheHeaderSize;
    if (expected.beats > body / 8 || expected.points > (body - (8 * expected.beats)) / 3 ||
        body != (8 * expected.beats) + (3 * expected.points)) {
        return refuse("the wrong size");
    }
    return CheckedFile{.fd = std::move(fd), .path = path};
}

} // namespace

std::optional<std::filesystem::path>
cache_directory_path(std::optional<std::string_view> home,
                     [[maybe_unused]] std::optional<std::string_view> xdg_cache_home,
                     std::optional<std::string_view> account_home) {
#ifndef __APPLE__
    if (const auto xdg = absolute(xdg_cache_home)) {
        return *xdg / kDirectoryName;
    }
#endif
    if (const auto dir = absolute(home)) {
        return under_home(*dir);
    }
    if (const auto dir = absolute(account_home)) {
        return under_home(*dir);
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> default_cache_directory_path() {
    const std::optional<std::string_view> home = variable("HOME");
    const std::optional<std::string_view> xdg = variable("XDG_CACHE_HOME");
    if (std::optional<std::filesystem::path> path = cache_directory_path(home, xdg, {})) {
        return path;
    }
    const std::optional<std::string> account = account_home();
    if (!account) {
        return std::nullopt;
    }
    return cache_directory_path(home, xdg, *account);
}

std::expected<void, std::string> prepare_cache_folder(const std::filesystem::path& folder,
                                                      bool named) {
    const std::expected<void, ipc::StateDirectoryFailure> opened =
        ipc::open_state_directory(folder, named);
    if (opened) {
        return {};
    }
    const std::string why = ipc::describe(opened.error(), "--cache-dir");
    if (named) {
        return std::unexpected{std::format("--cache-dir {}: {}", folder.string(), why)};
    }
    return std::unexpected{std::format("the cache folder {}: {}", folder.string(), why)};
}

CacheHeader header_of(const CacheContents& contents) noexcept {
    return CacheHeader{
        .hash = contents.hash,
        .hash_version = contents.hash_version,
        .beats_version = contents.beats_version,
        .waveform_version = contents.waveform_version,
        .sample_rate = contents.sample_rate,
        .frames = contents.frames,
        .beats = contents.beats.size(),
        .points = contents.points.size(),
    };
}

std::filesystem::path cache_file_path(const std::filesystem::path& folder,
                                      const std::array<std::uint8_t, 16>& hash,
                                      std::uint32_t hash_version) {
    const std::string digits = hex(hash);
    return folder / kCacheFilesFolderName / digits.substr(0, 2) / file_name(digits, hash_version);
}

std::expected<void, std::string> write_cache_file(const std::filesystem::path& folder,
                                                  const CacheContents& contents) {
    const std::string digits = hex(contents.hash);
    const std::filesystem::path files = folder / kCacheFilesFolderName;
    const std::filesystem::path shard = files / digits.substr(0, 2);
    const std::string name = file_name(digits, contents.hash_version);
    const std::string temporary = name + std::string{kTemporaryExtension};

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
    const ipc::Fd top{::open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (!top.valid()) {
        return std::unexpected{
            std::format("can't open {}: {}", folder.string(), error_text(errno))};
    }
    std::expected<ipc::Fd, std::string> files_folder =
        make_folder_at(top.get(), std::string{kCacheFilesFolderName}, files);
    if (!files_folder) {
        return std::unexpected{std::move(files_folder.error())};
    }
    std::expected<ipc::Fd, std::string> shard_folder =
        make_folder_at(files_folder->get(), digits.substr(0, 2), shard);
    if (!shard_folder) {
        return std::unexpected{std::move(shard_folder.error())};
    }
    const int dir = shard_folder->get();

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): openat() is variadic
    ipc::Fd file{::openat(dir, temporary.c_str(),
                          O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600)};
    if (!file.valid()) {
        return std::unexpected{
            std::format("can't create {}: {}", (shard / temporary).string(), error_text(errno))};
    }
    const std::string bytes = serialize(contents);
    // A temporary file that a killed run left keeps its mode when truncated.
    std::optional<int> failed;
    if (::fchmod(file.get(), 0600) != 0) {
        failed = errno;
    }
    if (!failed) {
        failed = write_all(file.get(), bytes);
    }
    if (!failed && ::fsync(file.get()) != 0) {
        failed = errno;
    }
    if (!failed && ::close(file.release()) != 0) {
        failed = errno;
    }
    if (!failed && ::renameat(dir, temporary.c_str(), dir, name.c_str()) != 0) {
        failed = errno;
    }
    if (failed) {
        file.reset();
        static_cast<void>(::unlinkat(dir, temporary.c_str(), 0));
        return std::unexpected{
            std::format("can't write {}: {}", (shard / name).string(), error_text(*failed))};
    }
    return {};
}

std::expected<void, std::string> check_cache_file(const std::filesystem::path& folder,
                                                  const CacheHeader& expected) {
    std::expected<CheckedFile, std::string> checked = open_checked(folder, expected);
    if (!checked) {
        return std::unexpected{std::move(checked.error())};
    }
    return {};
}

std::expected<CacheContents, std::string> read_cache_file(const std::filesystem::path& folder,
                                                          const CacheHeader& expected) {
    std::expected<CheckedFile, std::string> checked = open_checked(folder, expected);
    if (!checked) {
        return std::unexpected{std::move(checked.error())};
    }
    const auto refuse = [&checked](std::string_view why) {
        return std::unexpected{std::format("{}: {}", checked->path.string(), why)};
    };
    // open_checked() has checked the counts against the file's size.
    const auto beat_bytes = static_cast<std::size_t>(8 * expected.beats);
    std::vector<std::uint8_t> body(beat_bytes + static_cast<std::size_t>(3 * expected.points));
    if (const std::expected<void, std::string> read =
            read_all(checked->fd.get(), body, static_cast<::off_t>(kCacheHeaderSize));
        !read) {
        return refuse(read.error());
    }
    const std::span<const std::uint8_t> in{body};

    CacheContents contents{
        .hash = expected.hash,
        .hash_version = expected.hash_version,
        .beats_version = expected.beats_version,
        .waveform_version = expected.waveform_version,
        .sample_rate = expected.sample_rate,
        .frames = expected.frames,
        .beats = {},
        .points = {},
    };
    contents.beats.reserve(static_cast<std::size_t>(expected.beats));
    for (std::size_t offset = 0; offset < beat_bytes; offset += 8) {
        const std::uint64_t beat = get(in, offset, 8);
        if (beat >= expected.frames) {
            return refuse("a beat past the end");
        }
        if (!contents.beats.empty() && beat <= contents.beats.back()) {
            return refuse("beats that don't increase");
        }
        contents.beats.push_back(beat);
    }
    contents.points.reserve(static_cast<std::size_t>(expected.points));
    for (std::size_t offset = beat_bytes; offset < in.size(); offset += 3) {
        contents.points.push_back(
            ipc::WaveformPoint{.low = in[offset], .mid = in[offset + 1], .high = in[offset + 2]});
    }
    return contents;
}

} // namespace ks::library
