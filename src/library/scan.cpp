// SPDX-License-Identifier: GPL-3.0-or-later
// Scanning the music folders (specs/scanner/spec.md requirements 10 to 14,
// 19, 21, 22, and 25 to 27): the walks and their transactions, then the reads
// (reading.cpp).

#include <ks/library/scan.h>

#include <ks/library/database.h>

#include "lookup.h"
#include "reading.h"
#include "walk.h"
#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Statement.h>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::library {

namespace {

namespace fs = std::filesystem;
using detail::FileStatus;
using detail::FolderWalk;
using detail::printable;

/// A music folder to scan.
struct Folder {
    std::int64_t id = 0;
    std::string path;
};

/// A file's row, as the walk compares it.
struct Row {
    std::int64_t id = 0;
    std::string path;
    FileStatus status;
    bool missing = false;
};

using detail::ReadOutcome;
using detail::ReadRequest;

/// `relative`, a path in the music folder `root`, as a full path.
std::string full_path(std::string_view root, std::string_view relative) {
    std::string full{root};
    if (!full.ends_with('/')) {
        full += '/';
    }
    full += relative;
    return full;
}

/// Whether `path` is under one of `unlisted`, the subfolders that couldn't
/// be listed ("" being the music folder itself).
bool under(std::string_view path, const std::vector<detail::WalkProblem>& unlisted) {
    return std::ranges::any_of(unlisted, [path](const detail::WalkProblem& problem) {
        return problem.path.empty() ||
               (path.size() > problem.path.size() && path.starts_with(problem.path) &&
                path[problem.path.size()] == '/');
    });
}

/// Rolls back the connection's open transaction, if it has one.
void roll_back(SQLite::Database& db) noexcept {
    if (::sqlite3_get_autocommit(db.getHandle()) != 0) {
        return;
    }
    static_cast<void>(db.tryExec("ROLLBACK"));
}

class Scanner {
public:
    Scanner(SQLite::Database& db, const ScanOptions& options)
        : db_{&db}, options_{&options},
          start_{
              std::chrono::floor<std::chrono::seconds>(options.start).time_since_epoch().count()} {}

    /// Scans `folders`, sorted by path.
    ScanReport run(const std::vector<Folder>& folders, const Connect& connect) && {
        report_.whole = true;
        whole_.assign(folders.size(), false);
        for (std::size_t i = 0; i < folders.size(); ++i) {
            const Folder& folder = folders.at(i);
            report_.folders.push_back({.path = folder.path, .offline = false, .counts = {}});
            walk(i, folder);
        }
        read_files(connect);
        finish(folders);
        return std::move(report_);
    }

private:
    void say(std::string line) {
        if (options_->on_message) {
            options_->on_message(line);
        }
        report_.messages.push_back(std::move(line));
    }

    FolderReport& folder_report(std::size_t index) { return report_.folders.at(index); }

    /// The rows of the music folder `id`, sorted by the bytes of their paths.
    std::vector<Row> rows_of(std::int64_t id) {
        std::vector<Row> rows;
        SQLite::Statement query{*db_, "SELECT id, path, size, mtime_ns, ctime_ns, "
                                      "missing_since IS NOT NULL FROM files WHERE folder_id = ?"};
        query.bind(1, id);
        while (query.executeStep()) {
            rows.push_back({.id = query.getColumn(0).getInt64(),
                            .path = query.getColumn(1).getString(),
                            .status = {.size = query.getColumn(2).getInt64(),
                                       .mtime_ns = query.getColumn(3).getInt64(),
                                       .ctime_ns = query.getColumn(4).getInt64()},
                            .missing = query.getColumn(5).getInt() != 0});
        }
        std::ranges::sort(rows, {}, &Row::path);
        return rows;
    }

    /// Walks one music folder, works out what needs reading, and writes the
    /// walk's transaction (requirements 11 to 14, 19, and 21).
    void walk(std::size_t index, const Folder& folder) {
        const std::string shown = printable(folder.path);
        auto walked = detail::walk_folder(folder.path);
        if (!walked) {
            offline(index, std::format("{}: offline: {}", shown, walked.error().error));
            return;
        }
        const FolderWalk& found = *walked;
        const std::vector<Row> rows = rows_of(folder.id);
        if (found.whole() && found.files.empty() && found.skipped.empty()) {
            const auto present = std::ranges::count(rows, false, &Row::missing);
            if (present > 0) {
                offline(index,
                        std::format("{}: offline: it holds no music files, but the library has "
                                    "{} files in it; to empty it, remove the music folder and "
                                    "add it again",
                                    shown, present));
                return;
            }
        }

        report_problems(index, folder, found);
        const Changes changes = classify(index, folder, found, rows);
        folder_report(index).counts.missing += changes.gone.size();
        for (const std::int64_t id : changes.gone) {
            marked_.emplace(id, index);
        }
        whole_.at(index) = found.whole();
        if (!found.whole()) {
            report_.whole = false;
        }
        write_walk(changes);
    }

    /// The ids of the rows a walk marks missing, and of those back again.
    struct Changes {
        std::vector<std::int64_t> gone;
        std::vector<std::int64_t> back;
    };

    /// The lines for what the walk couldn't list, and the names it skipped
    /// (requirements 7 and 21).
    void report_problems(std::size_t index, const Folder& folder, const FolderWalk& found) {
        for (const auto* list : {&found.unlisted, &found.unstatable}) {
            for (const detail::WalkProblem& problem : *list) {
                say(std::format("{}: can't list: {}",
                                printable(full_path(folder.path, problem.path)), problem.error));
            }
        }
        for (const detail::SkippedName& name : found.skipped) {
            say(std::format("warning: {}: skipped: {}",
                            printable(full_path(folder.path, name.path)),
                            detail::describe(name.reason)));
            ++folder_report(index).counts.skipped;
        }
    }

    /// Compares what the walk found with the folder's rows (requirements 11
    /// to 13, and 21): counts the unchanged, queues what needs reading, and
    /// returns what the walk's transaction writes.
    Changes classify(std::size_t index, const Folder& folder, const FolderWalk& found,
                     const std::vector<Row>& rows) {
        FolderCounts& counts = folder_report(index).counts;
        Changes changes;
        const auto needs_reading = [&](const std::string& path, std::optional<std::int64_t> id) {
            to_read_.push_back({.folder = index,
                                .folder_id = folder.id,
                                .path = path,
                                .full_path = full_path(folder.path, path),
                                .row = id});
        };
        // Both lists are sorted by the bytes of their paths: merge them.
        auto row = rows.begin();
        const auto leave_or_mark = [&](const Row& unmatched) {
            const bool unstatable =
                std::ranges::any_of(found.unstatable, [&](const detail::WalkProblem& problem) {
                    return problem.path == unmatched.path;
                });
            if (!unmatched.missing && !unstatable && !under(unmatched.path, found.unlisted)) {
                changes.gone.push_back(unmatched.id);
            }
        };
        for (const detail::FoundFile& file : found.files) {
            while (row != rows.end() && row->path < file.path) {
                leave_or_mark(*row);
                ++row;
            }
            ++counts.found;
            if (row != rows.end() && row->path == file.path) {
                if (!options_->full && row->status == file.status) {
                    ++counts.unchanged;
                    if (row->missing) {
                        changes.back.push_back(row->id);
                    }
                } else {
                    needs_reading(file.path, row->id);
                }
                ++row;
            } else {
                needs_reading(file.path, std::nullopt);
            }
        }
        for (; row != rows.end(); ++row) {
            leave_or_mark(*row);
        }
        return changes;
    }

    /// The walk's transaction (requirement 14), if it has anything to write.
    void write_walk(const Changes& changes) {
        if (changes.gone.empty() && changes.back.empty()) {
            return;
        }
        try {
            db_->exec("BEGIN IMMEDIATE");
            SQLite::Statement mark{*db_, "UPDATE files SET missing_since = ? WHERE id = ?"};
            for (const std::int64_t id : changes.gone) {
                mark.bind(1, start_);
                mark.bind(2, id);
                mark.exec();
                mark.reset();
            }
            SQLite::Statement clear{*db_, "UPDATE files SET missing_since = NULL WHERE id = ?"};
            for (const std::int64_t id : changes.back) {
                clear.bind(1, id);
                clear.exec();
                clear.reset();
            }
            db_->exec("COMMIT");
        } catch (...) {
            roll_back(*db_);
            throw;
        }
    }

    void offline(std::size_t index, std::string message) {
        folder_report(index).offline = true;
        report_.whole = false;
        say(std::move(message));
    }

    /// Reads the files that need it (requirements 15 to 18, and 23), and
    /// counts what became of each. A folder with a file left unavailable
    /// isn't scanned whole.
    void read_files(const Connect& connect) {
        const detail::ReadSink sink{
            .say = [this](std::string line) { say(std::move(line)); },
            .done =
                [this](std::size_t index, ReadOutcome outcome) {
                    const std::size_t folder = to_read_.at(index).folder;
                    FolderCounts& counts = folder_report(folder).counts;
                    switch (outcome) {
                    case ReadOutcome::Added:
                        ++counts.added;
                        break;
                    case ReadOutcome::Changed:
                        ++counts.changed;
                        break;
                    case ReadOutcome::Moved:
                        ++counts.moved;
                        break;
                    case ReadOutcome::Refused:
                        ++counts.refused;
                        break;
                    case ReadOutcome::Unavailable:
                        ++counts.unavailable;
                        whole_.at(folder) = false;
                        report_.whole = false;
                        break;
                    }
                },
            // A file this scan marked missing that moved within its music
            // folder is only moved there (requirement 26).
            .moved =
                [this](std::size_t index, std::int64_t row) {
                    const auto at = marked_.find(row);
                    if (at != marked_.end() && at->second == to_read_.at(index).folder) {
                        --folder_report(at->second).counts.missing;
                    }
                },
        };
        detail::read_files(*db_, *options_, start_, to_read_, connect, sink);
    }

    /// Sets `scanned_at` for the folders scanned whole (requirement 22).
    void finish(const std::vector<Folder>& folders) {
        if (std::ranges::none_of(whole_, [](bool whole) { return whole; })) {
            return;
        }
        try {
            db_->exec("BEGIN IMMEDIATE");
            SQLite::Statement stamp{*db_, "UPDATE music_folders SET scanned_at = ? WHERE id = ?"};
            for (std::size_t i = 0; i < folders.size(); ++i) {
                if (whole_.at(i)) {
                    stamp.bind(1, start_);
                    stamp.bind(2, folders.at(i).id);
                    stamp.exec();
                    stamp.reset();
                }
            }
            db_->exec("COMMIT");
        } catch (...) {
            roll_back(*db_);
            throw;
        }
    }

    SQLite::Database* db_;
    const ScanOptions* options_;
    std::int64_t start_ = 0;
    ScanReport report_;
    /// For each folder: walked whole, with every file that needed reading
    /// read or refused.
    std::vector<bool> whole_;
    /// In folder-path, then path, order.
    std::vector<ReadRequest> to_read_;
    /// The rows this scan marked missing, with their folders' indices.
    std::map<std::int64_t, std::size_t> marked_;
};

/// Every music folder, sorted by the bytes of its path.
std::vector<Folder> all_folders(SQLite::Database& db) {
    std::vector<Folder> folders;
    SQLite::Statement query{db, "SELECT id, path FROM music_folders"};
    while (query.executeStep()) {
        folders.push_back(
            {.id = query.getColumn(0).getInt64(), .path = query.getColumn(1).getString()});
    }
    std::ranges::sort(folders, {}, &Folder::path);
    return folders;
}

/// The music folders that `named` names (all, if it's empty), each once,
/// sorted by path; or the first that isn't in the library.
std::expected<std::vector<Folder>, ScanFailure> chosen(std::vector<Folder> all,
                                                       const std::vector<fs::path>& named) {
    if (named.empty()) {
        return all;
    }
    std::vector<bool> wanted(all.size(), false);
    for (const fs::path& path : named) {
        bool found = false;
        for (const std::string& candidate : detail::folder_candidates(path)) {
            const auto at = std::ranges::find(all, candidate, &Folder::path);
            if (at != all.end()) {
                wanted.at(static_cast<std::size_t>(at - all.begin())) = true;
                found = true;
                break;
            }
        }
        if (!found) {
            return std::unexpected{
                ScanFailure{.error = ScanError::NotFound,
                            .message = std::format("{} isn't a music folder in the library",
                                                   printable(path.string()))}};
        }
    }
    std::vector<Folder> folders;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (wanted.at(i)) {
            folders.push_back(std::move(all.at(i)));
        }
    }
    return folders;
}

} // namespace

std::expected<ScanReport, ScanFailure> scan(Database& database, const ScanOptions& options,
                                            const Connect& connect) {
    if (database.read_only()) {
        return std::unexpected{
            ScanFailure{.error = ScanError::ReadOnly,
                        .message = "can't scan: the library was opened read-only"}};
    }
    SQLite::Database* const db = database.connection();
    if (db == nullptr) {
        return std::unexpected{ScanFailure{.error = ScanError::Database,
                                           .message = "can't scan: no database is open"}};
    }
    try {
        auto folders = chosen(all_folders(*db), options.folders);
        if (!folders) {
            return std::unexpected{std::move(folders.error())};
        }
        return Scanner{*db, options}.run(*folders, connect);
    } catch (const std::exception& error) {
        roll_back(*db);
        return std::unexpected{ScanFailure{.error = ScanError::Database,
                                           .message = std::format("can't scan: {}", error.what())}};
    }
}

std::string describe(const FolderReport& report) {
    const FolderCounts& c = report.counts;
    return std::format("{}: {} found, {} new, {} moved, {} changed, {} unchanged, {} refused, "
                       "{} unavailable, {} missing, {} skipped",
                       report.path, c.found, c.added, c.moved, c.changed, c.unchanged, c.refused,
                       c.unavailable, c.missing, c.skipped);
}

} // namespace ks::library
