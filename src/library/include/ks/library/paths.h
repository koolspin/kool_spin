// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The library folder: where `library.db`, its lock, and its backups live
/// (ADR 0004 §6, specs/library-core/spec.md requirements 3 and 6).

#include <filesystem>
#include <optional>
#include <string_view>

namespace ks::library {

/// The database's file name in the library folder.
inline constexpr std::string_view kDatabaseName = "library.db";

/// The writer's lock: `ks::ipc::LockFile` with this name, so the file is
/// `library.lock`.
inline constexpr std::string_view kLockName = "library";

/// The backups' folder in the library folder.
inline constexpr std::string_view kBackupFolderName = "backups";

/// The library folder for these values, each of which may be missing; one
/// that isn't an absolute path counts as missing.
/// - Linux: `<xdg_data_home>/kool_spin`, or else
///   `<home>/.local/share/kool_spin`, or else the same under `account_home`.
/// - macOS: `<home>/Library/Application Support/kool_spin`, or else the same
///   under `account_home`.
///
/// Nothing if all that it could use are missing.
[[nodiscard]] std::optional<std::filesystem::path>
library_directory_path(std::optional<std::string_view> home,
                       std::optional<std::string_view> xdg_data_home,
                       std::optional<std::string_view> account_home);

/// library_directory_path() for `HOME`, `XDG_DATA_HOME`, and the effective
/// user's home directory in the user database, which it reads only if it's
/// needed.
[[nodiscard]] std::optional<std::filesystem::path> default_library_directory_path();

} // namespace ks::library
