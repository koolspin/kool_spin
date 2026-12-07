// SPDX-License-Identifier: GPL-3.0-or-later
// The backups' names and folder (specs/library-core/spec.md requirements 14,
// 15, and 17).

#include "backups.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace ks::library::detail {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kPrefix = "library-";
constexpr std::string_view kSuffix = ".db";
constexpr std::string_view kTemporarySuffix = ".db.tmp";
// YYYYMMDDTHHMMSSZ
constexpr std::size_t kTimeLength = 16;

/// `text`, one to four ASCII digits, as a number; otherwise none.
std::optional<int> digits(std::string_view text) {
    if (text.empty() || text.size() > 4) {
        return std::nullopt;
    }
    int value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        value = (value * 10) + (c - '0');
    }
    return value;
}

/// The time in `text`, if it is exactly YYYYMMDDTHHMMSSZ and valid.
std::optional<std::chrono::sys_seconds> parse_time(std::string_view text) {
    if (text.size() != kTimeLength || text.substr(8, 1) != "T" || text.substr(15, 1) != "Z") {
        return std::nullopt;
    }
    const std::optional<int> year = digits(text.substr(0, 4));
    const std::optional<int> month = digits(text.substr(4, 2));
    const std::optional<int> day = digits(text.substr(6, 2));
    const std::optional<int> hour = digits(text.substr(9, 2));
    const std::optional<int> minute = digits(text.substr(11, 2));
    const std::optional<int> second = digits(text.substr(13, 2));
    if (!year || !month || !day || !hour || !minute || !second) {
        return std::nullopt;
    }
    const std::chrono::year_month_day date{std::chrono::year{*year},
                                           std::chrono::month{static_cast<unsigned>(*month)},
                                           std::chrono::day{static_cast<unsigned>(*day)}};
    if (!date.ok() || *hour > 23 || *minute > 59 || *second > 59) {
        return std::nullopt;
    }
    return std::chrono::sys_days{date} + std::chrono::hours{*hour} + std::chrono::minutes{*minute} +
           std::chrono::seconds{*second};
}

} // namespace

std::string backup_name(std::chrono::sys_seconds time) {
    const std::chrono::sys_days day = std::chrono::floor<std::chrono::days>(time);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss clock{time - day};
    return std::format("{}{:04}{:02}{:02}T{:02}{:02}{:02}Z{}", kPrefix,
                       static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                       static_cast<unsigned>(date.day()), clock.hours().count(),
                       clock.minutes().count(), clock.seconds().count(), kSuffix);
}

std::string backup_temporary_name(std::chrono::sys_seconds time) {
    return backup_name(time) + ".tmp";
}

std::optional<std::chrono::sys_seconds> parse_backup_name(std::string_view name) {
    if (name.size() != kPrefix.size() + kTimeLength + kSuffix.size() ||
        !name.starts_with(kPrefix) || !name.ends_with(kSuffix)) {
        return std::nullopt;
    }
    return parse_time(name.substr(kPrefix.size(), kTimeLength));
}

bool is_backup_temporary_name(std::string_view name) noexcept {
    return name.size() >= kPrefix.size() + kTemporarySuffix.size() && name.starts_with(kPrefix) &&
           name.ends_with(kTemporarySuffix);
}

std::expected<BackupsFolder, std::error_code> scan_backups(const fs::path& folder) {
    BackupsFolder found;
    std::error_code error;
    fs::directory_iterator it{folder, error};
    if (error) {
        if (error == std::errc::no_such_file_or_directory) {
            return found;
        }
        return std::unexpected(error);
    }
    for (; it != fs::directory_iterator{}; it.increment(error)) {
        // symlink_status: a link to a file isn't a plain file.
        std::error_code status_error;
        const fs::file_status status = it->symlink_status(status_error);
        if (status_error) {
            return std::unexpected(status_error);
        }
        if (!fs::is_regular_file(status)) {
            continue;
        }
        const std::string name = it->path().filename().string();
        if (const std::optional<std::chrono::sys_seconds> time = parse_backup_name(name)) {
            found.backups.push_back(BackupFile{.path = it->path(), .time = *time});
        } else if (is_backup_temporary_name(name)) {
            found.temporaries.push_back(it->path());
        }
    }
    if (error) {
        return std::unexpected(error);
    }
    std::ranges::sort(found.backups, {}, &BackupFile::time);
    std::ranges::sort(found.temporaries);
    return found;
}

bool backup_due(int version, bool migrating, std::chrono::sys_seconds now,
                std::span<const BackupFile> backups) noexcept {
    if (version < 1) {
        return false;
    }
    if (migrating) {
        return true;
    }
    return std::ranges::none_of(backups, [now](const BackupFile& backup) {
        return backup.time >= now - kBackupInterval && backup.time <= now;
    });
}

std::vector<BackupFile> backups_to_remove(std::span<const BackupFile> backups, std::size_t keep) {
    std::vector<BackupFile> sorted{backups.begin(), backups.end()};
    // Newest first; those after the first `keep` go.
    std::ranges::sort(sorted, std::ranges::greater{}, &BackupFile::time);
    if (sorted.size() <= keep) {
        return {};
    }
    sorted.erase(sorted.begin(),
                 sorted.begin() + static_cast<std::vector<BackupFile>::difference_type>(keep));
    return sorted;
}

} // namespace ks::library::detail
