// SPDX-License-Identifier: GPL-3.0-or-later
// ks_library_helper: a helper for the library-core acceptance tests
// (specs/library-core/spec.md). It prints each line to standard output as it
// happens, and ends after 60 s whatever it's doing, so that nothing a failed
// test leaves runs for long.
//
//   ks_library_helper hold <library> <music-folder>
//       Opens the library as a writer, adds the music folder, prints `ready`,
//       and waits, holding the writer's lock, until a signal ends it.
//   ks_library_helper lock <library>
//       Takes only the writer's lock, prints `ready`, and waits.
//   ks_library_helper write <library>
//       Opens the library as a writer with test_migrations.h's with_rows(),
//       prints `ready`, then commits transactions of 1,000 rows, numbered on
//       from the last in the database, printing each one's number once it's
//       committed, until a signal ends it.
//   ks_library_helper migrate <library>
//       Prints `start`, opens the library as a writer with
//       with_slow_migration(), and prints `done`.
//   ks_library_helper backup <library> <seconds>
//       Prints `start`, opens the library as a writer with the clock at
//       <seconds> since the Unix epoch, and prints `done`.
//
// Exit statuses: 0 when done, 1 when opening fails (the reason on standard
// error), 2 for a bad command line.

#include <ks/ipc/runtime_dir.h>
#include <ks/library/database.h>
#include <ks/library/folders.h>
#include <ks/library/paths.h>

#include "test_migrations.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace library = ks::library;
namespace test = ks::library_core::test;

/// Writes `line` and a newline to standard output at once.
void say(std::string_view line) {
    const std::string text = std::string{line} + "\n";
    std::size_t written = 0;
    while (written < text.size()) {
        const std::string_view rest = std::string_view{text}.substr(written);
        const ssize_t result = ::write(STDOUT_FILENO, rest.data(), rest.size());
        if (result <= 0) {
            return;
        }
        written += static_cast<std::size_t>(result);
    }
}

int failed(const library::OpenFailure& failure) {
    std::cerr << "ks_library_helper: " << failure.message << '\n';
    return 1;
}

[[noreturn]] void wait_forever() {
    for (;;) {
        ::pause();
    }
}

int hold(const std::filesystem::path& folder, const std::filesystem::path& music) {
    std::expected<library::Database, library::OpenFailure> db = library::open_writer(folder, true);
    if (!db) {
        return failed(db.error());
    }
    if (!library::add_music_folder(*db, music, std::chrono::system_clock::now())) {
        std::cerr << "ks_library_helper: couldn't add the music folder\n";
        return 1;
    }
    say("ready");
    wait_forever();
}

int lock(const std::filesystem::path& folder) {
    const auto held = ks::ipc::LockFile::acquire(folder, library::kLockName);
    if (!held) {
        std::cerr << "ks_library_helper: couldn't take the lock\n";
        return 1;
    }
    say("ready");
    wait_forever();
}

int write(const std::filesystem::path& folder) {
    const std::vector<library::Migration> list = test::with_rows();
    std::expected<library::Database, library::OpenFailure> db =
        library::open_writer(folder, true, std::chrono::system_clock::now(), list);
    if (!db) {
        return failed(db.error());
    }
    SQLite::Database& connection = *db->connection();
    std::int64_t batch =
        connection.execAndGet("SELECT coalesce(max(batch), 0) FROM test_rows").getInt64();
    say("ready");
    SQLite::Statement insert{connection, "INSERT INTO test_rows (batch, n) VALUES (?, ?)"};
    for (;;) {
        ++batch;
        SQLite::Transaction transaction{connection, SQLite::TransactionBehavior::IMMEDIATE};
        for (int n = 0; n < 1'000; ++n) {
            insert.bind(1, batch);
            insert.bind(2, n);
            insert.exec();
            insert.reset();
        }
        transaction.commit();
        say(std::to_string(batch));
    }
}

int migrate(const std::filesystem::path& folder) {
    say("start");
    const std::vector<library::Migration> list = test::with_slow_migration();
    const std::expected<library::Database, library::OpenFailure> db =
        library::open_writer(folder, true, std::chrono::system_clock::now(), list);
    if (!db) {
        return failed(db.error());
    }
    say("done");
    return 0;
}

int backup(const std::filesystem::path& folder, std::string_view seconds) {
    say("start");
    const std::chrono::sys_seconds time{std::chrono::seconds{std::stoll(std::string{seconds})}};
    const std::expected<library::Database, library::OpenFailure> db =
        library::open_writer(folder, true, std::chrono::system_clock::time_point{time});
    if (!db) {
        return failed(db.error());
    }
    say("done");
    return 0;
}

int run(std::span<char*> args) {
    if (args.size() < 3) {
        return 2;
    }
    const std::string_view mode{args[1]};
    const std::filesystem::path folder{args[2]};
    if (mode == "hold" && args.size() == 4) {
        return hold(folder, args[3]);
    }
    if (mode == "lock" && args.size() == 3) {
        return lock(folder);
    }
    if (mode == "write" && args.size() == 3) {
        return write(folder);
    }
    if (mode == "migrate" && args.size() == 3) {
        return migrate(folder);
    }
    if (mode == "backup" && args.size() == 4) {
        return backup(folder, args[3]);
    }
    return 2;
}

} // namespace

int main(int argc, char** argv) {
    ::alarm(60);
    try {
        return run(std::span<char*>{argv, static_cast<std::size_t>(argc)});
    } catch (const std::exception& error) {
        std::cerr << "ks_library_helper: " << error.what() << '\n';
        return 1;
    }
}
