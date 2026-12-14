// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-core/spec.md: opening the database, its
// identity and version, migrations, the writer's lock, and when a music
// folder was added (requirements 6 to 13, 20, and 28).

#include <ks/library/database.h>

#include <ks/library/folders.h>

#include "library_support.h"
#include "test_migrations.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <csignal>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace ks::library_core::test;
using ks::library::Database;
using ks::library::open_reader;
using ks::library::open_writer;
using ks::library::OpenError;
using ks::library::OpenFailure;

using Opened = std::expected<Database, OpenFailure>;

/// `PRAGMA name` on `db`'s connection.
std::int64_t pragma(Database& db, const std::string& name) {
    REQUIRE(db.connection() != nullptr);
    return db.connection()->execAndGet("PRAGMA " + name).getInt64();
}

std::vector<std::string> columns(SQLite::Database& db, const std::string& table) {
    SQLite::Statement query{db, "SELECT name FROM pragma_table_info(?) ORDER BY cid"};
    query.bind(1, table);
    std::vector<std::string> names;
    while (query.executeStep()) {
        names.push_back(query.getColumn(0).getString());
    }
    return names;
}

/// Checks a database that open_writer() has just created.
void check_new(Opened& db, const fs::path& library) {
    REQUIRE(db.has_value());
    CHECK(db->schema_version() == kProgram);
    CHECK(!db->read_only());
    CHECK(pragma(*db, "application_id") == ks::library::kApplicationId);
    CHECK(pragma(*db, "user_version") == kProgram);
    CHECK(db->connection()->execAndGet("PRAGMA journal_mode").getString() == "wal");
    CHECK(pragma(*db, "synchronous") == 2);
    CHECK(pragma(*db, "foreign_keys") == 1);
    // Later versions add columns after these (specs/scanner/spec.md).
    const std::vector<std::string> folder_columns = columns(*db->connection(), "music_folders");
    REQUIRE(folder_columns.size() >= 3);
    CHECK(std::vector<std::string>(folder_columns.begin(), folder_columns.begin() + 3) ==
          std::vector<std::string>{"id", "path", "added_at"});
    CHECK(db->connection()->execAndGet("SELECT count(*) FROM music_folders").getInt() == 0);
    CHECK(db->backup() == ks::library::BackupOutcome::None);
    CHECK(backups(library).empty());
}

/// Makes `library/library.db` a SQLite database written directly: with
/// `application_id` `id`, `user_version` `version`, and, if `table`, a table.
void foreign_database(const fs::path& library, std::int64_t id, int version, bool table) {
    make_folder(library);
    SQLite::Database db{(library / "library.db").string(),
                        SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
    db.exec("PRAGMA application_id = " + std::to_string(id));
    db.exec("PRAGMA user_version = " + std::to_string(version));
    if (table) {
        db.exec("CREATE TABLE theirs (x INTEGER)");
    }
}

/// Checks that both opens refuse `library` with `error`, and change nothing.
void check_refused(const fs::path& library, OpenError error) {
    const fs::path file = library / "library.db";
    const std::optional<std::string> before = bytes_of(file);
    REQUIRE(before.has_value());
    const Opened writer = open_writer(library, true, at(kT0));
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == error);
    CHECK(!writer.error().message.empty());
    const Opened reader = open_reader(library, true, at(kT0));
    REQUIRE(!reader.has_value());
    CHECK(reader.error().error == error);
    CHECK(bytes_of(file) == before);
    CHECK(!fs::exists(library / "library.db-wal"));
    CHECK(backups(library).empty());
    CHECK(!fs::exists(library / "backups"));
}

} // namespace

TEST_CASE("Library database: a new one", "[library-core]") {
    const TempDir dir;

    SECTION("in an empty folder") {
        const fs::path library = dir.path() / "library";
        Opened db = open_writer(library, true, at(kT0));
        check_new(db, library);
        CHECK(fs::exists(library / "library.db"));
    }

    SECTION("from an empty file") {
        const fs::path library = dir.path() / "empty";
        make_folder(library);
        write_file(library / "library.db", "");
        Opened db = open_writer(library, true, at(kT0));
        check_new(db, library);
    }
}

TEST_CASE("Library database: not ours", "[library-core]") {
    const TempDir dir;

    SECTION("a text file") {
        const fs::path library = dir.path() / "text";
        make_folder(library);
        write_file(library / "library.db", "This is not a SQLite database, but it is long enough "
                                           "to look like one might be about to start.\n");
        check_refused(library, OpenError::NotADatabase);
    }

    SECTION("another application's database") {
        const fs::path library = dir.path() / "other";
        foreign_database(library, 0x12345678, 0, true);
        check_refused(library, OpenError::NotOurs);
    }

    SECTION("a database with no application_id and a table") {
        const fs::path library = dir.path() / "unmarked";
        foreign_database(library, 0, 0, true);
        check_refused(library, OpenError::NotOurs);
    }
}

TEST_CASE("Library database: newer than the program", "[library-core]") {
    const TempDir dir;
    const fs::path library = dir.path() / "library";
    foreign_database(library, ks::library::kApplicationId, kNext, true);
    check_refused(library, OpenError::Newer);

    const Opened writer = open_writer(library, true, at(kT0));
    REQUIRE(!writer.has_value());
    CHECK(writer.error().version == kNext);
    CHECK(writer.error().message.find(std::to_string(kNext)) != std::string::npos);
    CHECK(writer.error().message.find(std::to_string(kProgram)) != std::string::npos);
    const Opened reader = open_reader(library, true, at(kT0));
    REQUIRE(!reader.has_value());
    CHECK(reader.error().version == kNext);
}

TEST_CASE("Library database: migrations", "[library-core]") {
    const TempDir dir;

    SECTION("from the program's version to two more") {
        const fs::path library = dir.path() / "three";
        create_library(library);
        const std::vector<ks::library::Migration> list = with_three();
        Opened db = open_writer(library, true, at(kT0 + 60s), list);
        REQUIRE(db.has_value());
        CHECK(db->schema_version() == kAfterNext);
        CHECK(pragma(*db, "user_version") == kAfterNext);
        CHECK(has_table(*db->connection(), "t2"));
        CHECK(has_table(*db->connection(), "t3"));
        CHECK(has_table(*db->connection(), "music_folders"));
    }

    SECTION("a failed migration is rolled back alone") {
        const fs::path library = dir.path() / "failing";
        create_library(library);
        const std::vector<ks::library::Migration> list = with_failing_third();
        const Opened db = open_writer(library, true, at(kT0 + 60s), list);
        REQUIRE(!db.has_value());
        CHECK(db.error().error == OpenError::Migration);
        CHECK(db.error().version == kAfterNext);
        CHECK(db.error().message.find(std::to_string(kAfterNext)) != std::string::npos);
        // The first ran, in a transaction of its own; none of the second did.
        CHECK(query_int(library / "library.db", "PRAGMA user_version") == kNext);
        const SQLite::Database direct{(library / "library.db").string(), SQLite::OPEN_READONLY};
        CHECK(has_table(direct, "t2"));
        CHECK(!has_table(direct, "t3"));
    }

    SECTION("a reader treats an interrupted new database as new") {
        const fs::path library = dir.path() / "interrupted";
        make_folder(library);
        // What a writer leaves if it's killed after creating the file and
        // before migration 1 commits: version 0, no tables.
        {
            const SQLite::Database db{(library / "library.db").string(),
                                      SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
        }
        Opened db = open_reader(library, true, at(kT0));
        REQUIRE(db.has_value());
        CHECK(db->read_only());
        CHECK(db->schema_version() == kProgram);
        CHECK(pragma(*db, "application_id") == ks::library::kApplicationId);
        CHECK(has_table(*db->connection(), "music_folders"));
    }
}

TEST_CASE("Library database: a reader and an older version", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path library = dir.path() / "library";
    create_library(library);
    const std::vector<ks::library::Migration> list = with_two();

    SECTION("it migrates through the lock, then reads") {
        Opened db = open_reader(library, true, at(kT0 + 60s), list);
        REQUIRE(db.has_value());
        CHECK(db->read_only());
        CHECK(db->schema_version() == kNext);
        CHECK(has_table(*db->connection(), "t2"));
        // Backed up before migrating.
        CHECK(db->backup() == ks::library::BackupOutcome::Made);
        REQUIRE(backups(library).size() == 1);
        CHECK(query_int(library / "backups" / backups(library).front(), "PRAGMA user_version") ==
              kProgram);
    }

    SECTION("with the lock held elsewhere, it says who holds it") {
        Helper holder{scratch, {"lock", library.string()}};
        REQUIRE(holder.printed("ready"));
        const Opened db = open_reader(library, true, at(kT0 + 60s), list);
        REQUIRE(!db.has_value());
        CHECK(db.error().error == OpenError::NeedsUpgrade);
        CHECK(db.error().holder == holder.pid());
        CHECK(query_int(library / "library.db", "PRAGMA user_version") == kProgram);
    }
}

TEST_CASE("Library database: one writer", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path library = dir.path() / "library";
    const fs::path music = dir.path() / "music";
    make_folder(music);

    Helper writer{scratch, {"hold", library.string(), music.string()}};
    REQUIRE(writer.printed("ready"));
    CAPTURE(writer.err());

    const Opened second = open_writer(library, true, at(kT0));
    REQUIRE(!second.has_value());
    CHECK(second.error().error == OpenError::Locked);
    CHECK(second.error().holder == writer.pid());

    // A reader reads what the writer committed, while it holds the lock.
    {
        const Opened reader = open_reader(library, true, at(kT0));
        REQUIRE(reader.has_value());
        const auto folders = ks::library::music_folders(*reader);
        REQUIRE(folders.has_value());
        REQUIRE(folders->size() == 1);
        CHECK(folders->front().path == music.string());
    }

    writer.signal(SIGTERM);
    REQUIRE(writer.wait().has_value());
    const Opened after = open_writer(library, true, at(kT0));
    CHECK(after.has_value());
}

TEST_CASE("Library database: when a folder was added", "[library-core]") {
    const TempDir dir;
    const fs::path library = dir.path() / "library";
    const fs::path music = dir.path() / "music";
    make_folder(music);

    {
        Opened db = open_writer(library, true, at(kT0));
        REQUIRE(db.has_value());
        const auto added = ks::library::add_music_folder(*db, music, at(kT0));
        REQUIRE(added.has_value());
        CHECK(!added->already);
        CHECK(added->path == music.string());
        CHECK(db->connection()->execAndGet("SELECT added_at FROM music_folders").getInt64() ==
              1'796'571'000);
    }
    {
        Opened db = open_writer(library, true, at(kT0 + 3'600s));
        REQUIRE(db.has_value());
        const auto again = ks::library::add_music_folder(*db, music, at(kT0 + 3'600s));
        REQUIRE(again.has_value());
        CHECK(again->already);
        const auto folders = ks::library::music_folders(*db);
        REQUIRE(folders.has_value());
        REQUIRE(folders->size() == 1);
        CHECK(folders->front().added_at == kT0);
    }
}
