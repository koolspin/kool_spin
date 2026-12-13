// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-core/spec.md: backups (requirements 14
// to 19), through the API with a set clock.

#include <ks/library/database.h>
#include <ks/library/folders.h>

#include "library_support.h"
#include "test_migrations.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace {

using namespace ks::library_core::test;
using ks::library::BackupOutcome;
using ks::library::Database;
using ks::library::open_writer;
using ks::library::OpenFailure;

using Opened = std::expected<Database, OpenFailure>;

constexpr std::chrono::seconds kHour{3'600};
constexpr std::chrono::seconds kDay{86'400};

/// Opens `library` as a writer at `time`, and closes it. What happened to
/// the backup.
BackupOutcome open_at(const fs::path& library, std::chrono::sys_seconds time) {
    const Opened db = open_writer(library, true, at(time));
    REQUIRE(db.has_value());
    return db->backup();
}

} // namespace

TEST_CASE("Library backups: when", "[library-core]") {
    const TempDir dir;

    SECTION("daily, and before a migration") {
        const fs::path library = dir.path() / "library";
        // A new database has nothing to back up.
        CHECK(open_at(library, kT0) == BackupOutcome::None);
        CHECK(backups(library).empty());

        const std::chrono::sys_seconds first = kT0 + 60s;
        CHECK(open_at(library, first) == BackupOutcome::Made);
        CHECK(backups(library) == std::vector<std::string>{backup_name(first)});

        CHECK(open_at(library, first + (23 * kHour)) == BackupOutcome::None);
        CHECK(backups(library).size() == 1);

        const std::chrono::sys_seconds second = first + (25 * kHour);
        CHECK(open_at(library, second) == BackupOutcome::Made);
        CHECK(backups(library).size() == 2);

        // A migration is backed up whatever the time, before it runs.
        const std::chrono::sys_seconds third = second + 10s;
        const std::vector<ks::library::Migration> list = with_two();
        {
            const Opened db = open_writer(library, true, at(third), list);
            REQUIRE(db.has_value());
            CHECK(db->backup() == BackupOutcome::Made);
            CHECK(db->schema_version() == kNext);
            REQUIRE(db->backup_path().has_value());
            CHECK(db->backup_path().value_or(fs::path{}).filename() == backup_name(third));
        }
        REQUIRE(backups(library).size() == 3);
        CHECK(query_int(library / "backups" / backup_name(third), "PRAGMA user_version") ==
              kProgram);
    }

    SECTION("a backup dated in the future doesn't count") {
        const fs::path library = dir.path() / "future";
        CHECK(open_at(library, kT0) == BackupOutcome::None);
        CHECK(open_at(library, kT0 + (2 * kDay)) == BackupOutcome::Made);
        // Now the clock is back to a day before that backup.
        CHECK(open_at(library, kT0 + kDay) == BackupOutcome::Made);
        CHECK(backups(library) ==
              std::vector<std::string>{backup_name(kT0 + kDay), backup_name(kT0 + (2 * kDay))});
    }
}

TEST_CASE("Library backups: a complete copy", "[library-core]") {
    const TempDir dir;
    const fs::path library = dir.path() / "library";
    const fs::path one = dir.path() / "one";
    const fs::path two = dir.path() / "two";
    make_folder(one);
    make_folder(two);
    {
        Opened db = open_writer(library, true, at(kT0 - kDay));
        REQUIRE(db.has_value());
        REQUIRE(ks::library::add_music_folder(*db, one, at(kT0 - kDay)).has_value());
        REQUIRE(ks::library::add_music_folder(*db, two, at(kT0 - kDay)).has_value());
    }
    CHECK(open_at(library, kT0) == BackupOutcome::Made);
    REQUIRE(backups(library) == std::vector<std::string>{"library-20261206T153000Z.db"});

    const fs::path copy = library / "backups" / "library-20261206T153000Z.db";
    CHECK(integrity(copy) == "ok");
    SQLite::Database db{copy.string(), SQLite::OPEN_READONLY};
    CHECK(db.execAndGet("PRAGMA application_id").getInt64() == ks::library::kApplicationId);
    CHECK(db.execAndGet("PRAGMA user_version").getInt() == kProgram);
    SQLite::Statement query{db, "SELECT path FROM music_folders ORDER BY path"};
    std::vector<std::string> paths;
    while (query.executeStep()) {
        paths.push_back(query.getColumn(0).getString());
    }
    CHECK(paths == std::vector<std::string>{one.string(), two.string()});
}

TEST_CASE("Library backups: five kept", "[library-core]") {
    const TempDir dir;
    const fs::path library = dir.path() / "library";
    // 25 hours apart, so that each is due whichever side of exactly a day
    // counts as "within".
    const auto day = [](int n) { return kT0 + (n * 25 * kHour); };
    CHECK(open_at(library, kT0) == BackupOutcome::None);
    for (int n = 1; n <= 7; ++n) {
        CHECK(open_at(library, day(n)) == BackupOutcome::Made);
    }
    CHECK(backups(library).size() == 5);

    // What a killed backup leaves, and files that aren't backups.
    const fs::path folder = library / "backups";
    write_file(folder / "library-20261201T000000Z.db.tmp", "half a backup");
    write_file(folder / "notes.txt", "mine");
    write_file(folder / "library-today.db", "also mine");

    CHECK(open_at(library, day(8)) == BackupOutcome::Made);
    std::vector<std::string> expected;
    for (int n = 4; n <= 8; ++n) {
        expected.push_back(backup_name(day(n)));
    }
    CHECK(backups(library) == expected);
    CHECK(ending_with(folder, ".tmp").empty());
    CHECK(bytes_of(folder / "notes.txt") == "mine");
    CHECK(bytes_of(folder / "library-today.db") == "also mine");
}

TEST_CASE("Library backups: a failed backup", "[library-core]") {
    const TempDir dir;
    const fs::path library = dir.path() / "library";
    CHECK(open_at(library, kT0) == BackupOutcome::None);
    // A file where the folder should be: no backup can be made.
    write_file(library / "backups", "in the way");

    SECTION("is a warning when no migration needs it") {
        const Opened db = open_writer(library, true, at(kT0 + kDay));
        REQUIRE(db.has_value());
        CHECK(db->backup() == BackupOutcome::Failed);
        REQUIRE(db->warning().has_value());
        CHECK(!db->warning().value_or("").empty());
        CHECK(db->schema_version() == kProgram);
    }

    SECTION("stops a migration") {
        const std::vector<ks::library::Migration> list = with_two();
        const Opened db = open_writer(library, true, at(kT0 + kDay), list);
        REQUIRE(!db.has_value());
        CHECK(db.error().error == ks::library::OpenError::Backup);
        CHECK(query_int(library / "library.db", "PRAGMA user_version") == kProgram);
    }

    CHECK(bytes_of(library / "backups") == "in the way");
    CHECK(ending_with(library, ".tmp").empty());
}
