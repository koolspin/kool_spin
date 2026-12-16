// SPDX-License-Identifier: GPL-3.0-or-later
// The analysis cache (specs/analysis-storage/spec.md requirements 5 to 9).
// The cache files' functions are still stubs: the build loop writes them.

#include <ks/library/analysis_cache.h>

#include <ks/ipc/state_dir.h>

#include <pwd.h>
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

CacheHeader header_of(const CacheContents& /*contents*/) noexcept {
    return CacheHeader{};
}

std::filesystem::path cache_file_path(const std::filesystem::path& /*folder*/,
                                      const std::array<std::uint8_t, 16>& /*hash*/,
                                      std::uint32_t /*hash_version*/) {
    return {};
}

std::expected<void, std::string> write_cache_file(const std::filesystem::path& /*folder*/,
                                                  const CacheContents& /*contents*/) {
    return std::unexpected{std::string{kNotBuilt}};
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
