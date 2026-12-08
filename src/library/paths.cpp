// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/library/paths.h>

#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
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

/// The library folder under the home directory `home`.
std::filesystem::path under_home(const std::filesystem::path& home) {
#ifdef __APPLE__
    return home / "Library" / "Application Support" / kDirectoryName;
#else
    return home / ".local" / "share" / kDirectoryName;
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
library_directory_path(std::optional<std::string_view> home,
                       [[maybe_unused]] std::optional<std::string_view> xdg_data_home,
                       std::optional<std::string_view> account_home) {
#ifndef __APPLE__
    if (const auto xdg = absolute(xdg_data_home)) {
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

std::optional<std::filesystem::path> default_library_directory_path() {
    const std::optional<std::string_view> home = variable("HOME");
    const std::optional<std::string_view> xdg = variable("XDG_DATA_HOME");
    if (std::optional<std::filesystem::path> path = library_directory_path(home, xdg, {})) {
        return path;
    }
    const std::optional<std::string> account = account_home();
    if (!account) {
        return std::nullopt;
    }
    return library_directory_path(home, xdg, *account);
}

} // namespace ks::library
