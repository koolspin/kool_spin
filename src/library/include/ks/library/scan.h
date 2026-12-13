// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Scanning the music folders (ADR 0004 §4 and §5, specs/scanner/spec.md):
/// walking them, skipping unchanged files, having the rest read, and storing
/// what's found. Nothing here prints anything, or links ks::client: the
/// reader is given to scan(), so tests can give it one of their own.

#include <ks/ipc/messages.h>
#include <ks/library/database.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library {

/// The answer to a Reader::start_read() (specs/library-jobs/spec.md
/// requirement 16): what a worker found, or why not: Error Refused, Error
/// Unavailable, or Error NotSupported.
struct ReadAnswer {
    /// What start_read() returned.
    std::uint32_t request_id = 0;
    std::expected<ipc::msg::FileRead, ipc::msg::Error> result;
};

/// Why a reader couldn't do what was asked.
enum class ReaderError : std::uint8_t {
    /// next_read(): no answer came within the timeout. The answers owed are
    /// still owed.
    Timeout,
    /// The connection is lost, or kool_spin has stopped answering: no more
    /// answers will come.
    Lost,
    /// start_read(): this file couldn't be sent, and the reader carries on.
    /// next_read(): no answer is owed.
    Other,
};

struct ReaderFailure {
    ReaderError error = ReaderError::Other;
    /// One line, without a prefix.
    std::string message;
};

/// Has files read (requirement 28): shaped as ks::client::Session's
/// start_read() and next_read(). ks-library gives scan() one that wraps a
/// Session, and decides there when kool_spin has stopped answering, as
/// `ks-library read` does; tests give it their own.
class Reader {
public:
    Reader() = default;
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) = delete;
    Reader& operator=(Reader&&) = delete;
    virtual ~Reader() = default;

    /// Asks for the file open read-only as `file`, and returns its request
    /// ID without waiting for the answer. The caller may close `file` once
    /// this returns.
    [[nodiscard]] virtual std::expected<std::uint32_t, ReaderFailure> start_read(int file) = 0;

    /// The next answer to any start_read(), in the order they come, which
    /// may not be the order they were asked for.
    [[nodiscard]] virtual std::expected<ReadAnswer, ReaderFailure>
    next_read(std::chrono::milliseconds timeout) = 0;
};

/// Called once, when the first file needs reading (requirement 23): a
/// reader, or why there's none, in one line without a prefix.
using Connect = std::function<std::expected<std::unique_ptr<Reader>, std::string>()>;

/// How a scan runs (requirement 28).
struct ScanOptions {
    /// The music folders to scan, found as remove_music_folder() finds one;
    /// each must be absolute. Empty: every music folder.
    std::vector<std::filesystem::path> folders;
    /// `--full`: read every music file, whatever its status.
    bool full = false;
    /// The scan's start, from the writer's clock: stored, in whole seconds,
    /// as `added_at`, `missing_since`, and `scanned_at`.
    std::chrono::system_clock::time_point start = std::chrono::system_clock::now();
    /// How long after an Unavailable answer a file is asked for again, the
    /// first time and the second (requirement 20).
    std::chrono::milliseconds first_retry{1'000};
    std::chrono::milliseconds second_retry{5'000};
    /// The most answers in one transaction, and the longest a transaction
    /// waits for more before it's committed (requirement 18).
    std::size_t batch_files = 500;
    std::chrono::milliseconds batch_time{2'000};
    /// How often a progress line is given while files are being read
    /// (requirement 26).
    std::chrono::milliseconds progress_every{10'000};
    /// Given each line of requirement 26 for standard error, as it happens,
    /// without the `ks-library: ` prefix. May be empty.
    std::function<void(std::string_view)> on_message;
    /// Called after each batch of answers commits, with how many files it
    /// wrote. May be empty.
    std::function<void(std::size_t)> on_commit;
};

/// What a scan found in one music folder (requirement 26).
struct FolderCounts {
    /// Music files found: the sum of the six that follow.
    std::size_t found = 0;
    std::size_t added = 0;
    std::size_t moved = 0;
    std::size_t changed = 0;
    std::size_t unchanged = 0;
    std::size_t refused = 0;
    std::size_t unavailable = 0;
    /// Files this scan marked missing, except those that moved to another
    /// path in this folder.
    std::size_t missing = 0;
    /// Names that were skipped (requirement 7), which aren't in `found`.
    std::size_t skipped = 0;

    friend bool operator==(const FolderCounts&, const FolderCounts&) = default;
};

struct FolderReport {
    /// The music folder's stored path.
    std::string path;
    /// It was offline (requirement 19): nothing in it was changed, and it
    /// has no line on standard output.
    bool offline = false;
    FolderCounts counts;
};

/// What a scan did.
struct ScanReport {
    /// Every music folder scanned, sorted by the bytes of its path.
    std::vector<FolderReport> folders;
    /// Every line given to ScanOptions::on_message, in order.
    std::vector<std::string> messages;
    /// Requirement 27: every folder was walked whole, and every file that
    /// needed reading was read or refused.
    bool whole = false;
};

/// Why a scan couldn't run, or stopped.
enum class ScanError : std::uint8_t {
    /// A folder in ScanOptions::folders isn't in the library. Nothing was
    /// scanned.
    NotFound,
    /// The database was opened by open_reader().
    ReadOnly,
    /// An error from SQLite: what was committed stays (requirement 29).
    Database,
};

struct ScanFailure {
    ScanError error = ScanError::Database;
    /// One line, without a prefix.
    std::string message;
};

/// Scans the music folders (requirements 9 to 24): the walks first, then
/// the reads, through the reader that `connect` gives, if any file needs
/// reading.
[[nodiscard]] std::expected<ScanReport, ScanFailure>
scan(Database& database, const ScanOptions& options, const Connect& connect);

/// A folder's line on standard output (requirement 26), without its newline:
/// `<path>: <n> found, <n> new, <n> moved, <n> changed, <n> unchanged,
/// <n> refused, <n> unavailable, <n> missing, <n> skipped`.
[[nodiscard]] std::string describe(const FolderReport& report);

} // namespace ks::library
