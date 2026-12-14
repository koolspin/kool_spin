// SPDX-License-Identifier: GPL-3.0-or-later
// The helper program of specs/scanner/spec.md's acceptance tests, which they
// kill, or time against:
//
//   scan <library> <music>  adds <music> to the library in <library>, if it
//                           isn't there, and scans the library with the fake
//                           reader (fake_reader.h). Prints "reading" when the
//                           first file needs reading, "batch <n>" after each
//                           batch commits, with the files written so far,
//                           and at the end "whole" or "not whole", then
//                           describe()'s line for each folder that wasn't
//                           offline.
//   seed <library> <music>  adds <music> to the library, and writes a row
//                           directly for each file in it that ends in .mp3,
//                           with its status as stat() gives it, all of one
//                           track, without opening any. Prints "seeded <n>".
//
// Exits with status 0 if it did that, and 1 with a line on standard error if
// not.

#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/scan.h>

#include "fake_reader.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
namespace library = ks::library;

void say(std::string_view line) {
    std::cout << line << '\n' << std::flush;
}

int failed(std::string_view why) {
    std::cerr << "ks_scanner_helper: " << why << '\n';
    return 1;
}

std::int64_t nanoseconds(const struct timespec& time) {
    return (static_cast<std::int64_t>(time.tv_sec) * 1'000'000'000) + time.tv_nsec;
}

/// Opens the library, and adds `music` to it. The stored path, or nothing.
std::expected<std::string, std::string>
open_with(const fs::path& folder, const fs::path& music,
          std::expected<library::Database, library::OpenFailure>& db) {
    db = library::open_writer(folder, true);
    if (!db) {
        return std::unexpected{db.error().message};
    }
    const std::expected<library::Added, library::FolderFailure> added =
        library::add_music_folder(*db, music, std::chrono::system_clock::now());
    if (!added) {
        return std::unexpected{added.error().message};
    }
    return added->path;
}

int scan(const fs::path& folder, const fs::path& music) {
    std::expected<library::Database, library::OpenFailure> db =
        std::unexpected{library::OpenFailure{}};
    const std::expected<std::string, std::string> stored = open_with(folder, music, db);
    if (!stored) {
        return failed(stored.error());
    }
    const auto state = std::make_shared<ks::scanner::test::FakeState>();
    const library::Connect connect =
        [state]() -> std::expected<std::unique_ptr<library::Reader>, std::string> {
        say("reading");
        return std::make_unique<ks::scanner::test::FakeReader>(state);
    };
    library::ScanOptions options;
    std::size_t written = 0;
    options.on_commit = [&written](std::size_t files) {
        written += files;
        say("batch " + std::to_string(written));
    };
    const std::expected<library::ScanReport, library::ScanFailure> report =
        library::scan(*db, options, connect);
    if (!report) {
        return failed(report.error().message);
    }
    say(report->whole ? "whole" : "not whole");
    for (const library::FolderReport& one : report->folders) {
        if (!one.offline) {
            say(library::describe(one));
        }
    }
    return 0;
}

int seed(const fs::path& folder, const fs::path& music) {
    std::expected<library::Database, library::OpenFailure> db =
        std::unexpected{library::OpenFailure{}};
    const std::expected<std::string, std::string> stored = open_with(folder, music, db);
    if (!stored) {
        return failed(stored.error());
    }
    SQLite::Database& connection = *db->connection();
    SQLite::Statement find{connection, "SELECT id FROM music_folders WHERE path = ?"};
    find.bind(1, *stored);
    if (!find.executeStep()) {
        return failed("the music folder isn't there");
    }
    const std::int64_t folder_id = find.getColumn(0).getInt64();
    const std::int64_t now = std::chrono::duration_cast<std::chrono::seconds>(
                                 std::chrono::system_clock::now().time_since_epoch())
                                 .count();

    SQLite::Transaction transaction{connection, SQLite::TransactionBehavior::IMMEDIATE};
    connection.exec("INSERT INTO tracks (hash, hash_version, codec, sample_rate, channels, frames) "
                    "VALUES (zeroblob(16), 2, 'mp3', 44100, 2, 441000)");
    const std::int64_t track = connection.getLastInsertRowid();
    SQLite::Statement insert{
        connection,
        "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, title, "
        "artist, album, album_artist, genre, comment, composer, remixer, label, grouping, year, "
        "track_number, bpm, initial_key) VALUES (?, ?, ?, ?, ?, ?, ?, '', '', '', '', '', '', "
        "'', '', '', '', '', '', '', '')"};
    std::size_t count = 0;
    const fs::path root{*stored};
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator{root}) {
        if (!entry.is_regular_file() || entry.path().extension() != ".mp3") {
            continue;
        }
        struct stat status{};
        if (::stat(entry.path().c_str(), &status) != 0) {
            return failed("can't stat " + entry.path().string());
        }
#ifdef __APPLE__
        const std::int64_t mtime = nanoseconds(status.st_mtimespec);
        const std::int64_t ctime = nanoseconds(status.st_ctimespec);
#else
        const std::int64_t mtime = nanoseconds(status.st_mtim);
        const std::int64_t ctime = nanoseconds(status.st_ctim);
#endif
        insert.bind(1, folder_id);
        insert.bind(2, entry.path().lexically_relative(root).generic_string());
        insert.bind(3, static_cast<std::int64_t>(status.st_size));
        insert.bind(4, mtime);
        insert.bind(5, ctime);
        insert.bind(6, now);
        insert.bind(7, track);
        insert.exec();
        insert.reset();
        ++count;
    }
    transaction.commit();
    say("seeded " + std::to_string(count));
    return 0;
}

int run(std::span<char*> args) {
    if (args.size() != 4) {
        return failed("usage: ks_scanner_helper scan|seed <library> <music>");
    }
    const std::string_view mode{args[1]};
    const fs::path folder{args[2]};
    const fs::path music{args[3]};
    if (mode == "scan") {
        return scan(folder, music);
    }
    if (mode == "seed") {
        return seed(folder, music);
    }
    return failed("no mode " + std::string{mode});
}

} // namespace

int main(int argc, char** argv) {
    // A scan that hangs ends here, not in the test's deadline.
    ::alarm(600);
    try {
        return run(std::span<char*>{argv, static_cast<std::size_t>(argc)});
    } catch (const std::exception& error) {
        return failed(error.what());
    }
}
