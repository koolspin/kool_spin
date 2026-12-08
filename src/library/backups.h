// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: the backups' names, the backups folder, when a
/// backup is due, and which to remove (specs/library-core/spec.md
/// requirements 14 to 18), and making one, which open_writer() does.

#include <ks/library/database.h>

#include <SQLiteCpp/Database.h>

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ks::library::detail {

/// The backups folder's name, in the library folder.
inline constexpr std::string_view kBackupsFolderName = "backups";

/// How many backups a writer keeps (requirement 17).
inline constexpr std::size_t kBackupsKept = 5;

/// How recent a backup must be for no new one to be due (requirement 15).
inline constexpr std::chrono::seconds kBackupInterval{86'400};

/// A backup's file name for `time`: `library-YYYYMMDDTHHMMSSZ.db`, in UTC.
[[nodiscard]] std::string backup_name(std::chrono::sys_seconds time);

/// The temporary file a backup at `time` is written to first:
/// backup_name(time) followed by `.tmp`.
[[nodiscard]] std::string backup_temporary_name(std::chrono::sys_seconds time);

/// The time in a backup's file name, if `name` is exactly
/// `library-YYYYMMDDTHHMMSSZ.db` with a valid date and time; otherwise none.
[[nodiscard]] std::optional<std::chrono::sys_seconds> parse_backup_name(std::string_view name);

/// Whether `name` is `library-*.db.tmp`: what a killed backup leaves.
[[nodiscard]] bool is_backup_temporary_name(std::string_view name) noexcept;

/// A backup in the backups folder.
struct BackupFile {
    std::filesystem::path path;
    std::chrono::sys_seconds time;

    friend bool operator==(const BackupFile&, const BackupFile&) = default;
};

/// What the backups folder holds that is the writer's: backups, and the
/// temporary files of killed backups. Only plain files count; symbolic
/// links, folders, and everything else are ignored.
struct BackupsFolder {
    /// Oldest first.
    std::vector<BackupFile> backups;
    std::vector<std::filesystem::path> temporaries;
};

/// Lists the backups folder `folder`. A missing folder is an empty one;
/// any other error (including `folder` not being a folder) is returned.
[[nodiscard]] std::expected<BackupsFolder, std::error_code>
scan_backups(const std::filesystem::path& folder);

/// Whether a writer opening a database at `version` must make a backup at
/// `now` (requirement 15): the version is 1 or later, and either a migration
/// is about to run or none of `backups` is dated within [now − 24 h, now].
[[nodiscard]] bool backup_due(int version, bool migrating, std::chrono::sys_seconds now,
                              std::span<const BackupFile> backups) noexcept;

/// The backups to remove so that the `keep` newest, by the time in their
/// names, are left (requirement 17).
[[nodiscard]] std::vector<BackupFile> backups_to_remove(std::span<const BackupFile> backups,
                                                        std::size_t keep = kBackupsKept);

/// What step 5 of requirement 7 did.
struct BackupStep {
    BackupOutcome outcome = BackupOutcome::None;
    /// Made: the backup.
    std::optional<std::filesystem::path> path;
    /// Failed: what went wrong, one line.
    std::optional<std::string> problem;
};

/// Step 5 of requirement 7 (requirements 14 to 18): if a backup of `db`, at
/// `version`, is due at `now`, writes one to `library`'s backups folder with
/// `VACUUM INTO` a temporary file, syncs it, renames it, and syncs the
/// folder; then removes leftover temporary files and the oldest backups
/// beyond five. A failure leaves no temporary file behind. `migrating` says
/// whether a migration is about to run.
[[nodiscard]] BackupStep back_up_if_due(SQLite::Database& db, const std::filesystem::path& library,
                                        int version, bool migrating, std::chrono::sys_seconds now);

} // namespace ks::library::detail
