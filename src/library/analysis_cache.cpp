// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache (specs/analysis-storage/spec.md requirements 5 to 9).
// Checking and reading cache files are still stubs: the build loop writes
// them.

#include <ks/library/analysis_cache.h>

#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/state_dir.h>

#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::library {

namespace {

constexpr std::string_view kNotBuilt = "not built yet";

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

std::expected<void, std::string> check_cache_file(const std::filesystem::path& /*folder*/,
                                                  const CacheHeader& /*expected*/) {
    return std::unexpected{std::string{kNotBuilt}};
}

std::expected<CacheContents, std::string> read_cache_file(const std::filesystem::path& /*folder*/,
                                                          const CacheHeader& /*expected*/) {
    return std::unexpected{std::string{kNotBuilt}};
}

} // namespace ks::library
