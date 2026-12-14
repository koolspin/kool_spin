// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests in tests/acceptance/library-core/ don't reach of
// open_writer() and open_reader(): the messages, the odd identities, and the
// reader's empty library.

#include <ks/library/database.h>

#include <ks/ipc/runtime_dir.h>
#include <ks/library/paths.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ks::library::OpenError;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-library-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = name;
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
    ~TempDir() {
        if (!path_.empty()) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

} // namespace

TEST_CASE("Library writer: the lock's holder is named", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    auto first = ks::library::open_writer(library, true);
    REQUIRE(first.has_value());

    // flock() locks belong to the open file, so a second open in this
    // process is refused like another process's.
    const auto second = ks::library::open_writer(library, true);
    REQUIRE(!second.has_value());
    CHECK(second.error().error == OpenError::Locked);
    CHECK(second.error().holder == ::getpid());
    CHECK(second.error().message.find(std::to_string(::getpid())) != std::string::npos);

    // Destroying the database releases the lock.
    {
        const ks::library::Database closed = std::move(*first);
    }
    CHECK(ks::library::open_writer(library, true).has_value());
}

TEST_CASE("Library writer: a lock held without a database", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    fs::create_directory(library);
    fs::permissions(library, fs::perms::owner_all, fs::perm_options::replace);

    const auto lock = ks::ipc::LockFile::acquire(library, ks::library::kLockName);
    REQUIRE(lock.has_value());
    const auto writer = ks::library::open_writer(library, true);
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == OpenError::Locked);
    CHECK(writer.error().holder == ::getpid());
    // The lock comes before library.db.
    CHECK(!fs::exists(library / ks::library::kDatabaseName));
}

TEST_CASE("Library writer: a folder that's a file is a folder error", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    std::ofstream{library} << "not a folder\n";

    const auto writer = ks::library::open_writer(library, true);
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == OpenError::Folder);
    CHECK(writer.error().message.find(library.string()) != std::string::npos);
}

TEST_CASE("Library writer: no folder at all is a folder error", "[library]") {
    const auto writer = ks::library::open_writer(fs::path{}, false);
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == OpenError::Folder);
}

TEST_CASE("Library writer: no application_id and a version is someone else's", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    fs::create_directory(library);
    fs::permissions(library, fs::perms::owner_all, fs::perm_options::replace);
    {
        SQLite::Database db{(library / ks::library::kDatabaseName).string(),
                            SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
        db.exec("PRAGMA user_version = 1");
    }

    const auto writer = ks::library::open_writer(library, true);
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == OpenError::NotOurs);
    CHECK(writer.error().message.find("library.db") != std::string::npos);
}

TEST_CASE("Library writer: a list that isn't 1 to n is refused", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    const std::vector<std::vector<ks::library::Migration>> lists{
        {},
        {{.version = 2, .sql = "CREATE TABLE t (x INTEGER);"}},
        {{.version = 1, .sql = "CREATE TABLE t (x INTEGER);"},
         {.version = 3, .sql = "CREATE TABLE u (x INTEGER);"}},
        {{.version = 1, .sql = "CREATE TABLE t (x INTEGER);"},
         {.version = 1, .sql = "CREATE TABLE u (x INTEGER);"}},
    };
    for (const auto& list : lists) {
        const auto writer =
            ks::library::open_writer(library, true, std::chrono::system_clock::now(), list);
        REQUIRE(!writer.has_value());
        CHECK(writer.error().error == OpenError::Database);
    }
    // Refused before anything was created.
    CHECK(!fs::exists(library));
}

TEST_CASE("Library writer: a failed migration 1 leaves a new database", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    const std::vector<ks::library::Migration> failing{
        {.version = 1, .sql = "CREATE TABLE t (x INTEGER);\nINSERT INTO nowhere VALUES (1);"}};

    const auto writer =
        ks::library::open_writer(library, true, std::chrono::system_clock::now(), failing);
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == OpenError::Migration);
    CHECK(writer.error().version == 1);
    CHECK(writer.error().message.find("migration 1") != std::string::npos);
    CHECK(writer.error().message.find("nowhere") != std::string::npos);
    {
        SQLite::Database db{(library / ks::library::kDatabaseName).string(), SQLite::OPEN_READONLY};
        CHECK(db.execAndGet("PRAGMA application_id").getInt64() == 0);
        CHECK(db.execAndGet("PRAGMA user_version").getInt64() == 0);
        CHECK(db.execAndGet("SELECT count(*) FROM sqlite_schema").getInt64() == 0);
    }

    // So the next writer treats it as new.
    auto again = ks::library::open_writer(library, true);
    REQUIRE(again.has_value());
    CHECK(again->schema_version() == ks::library::kSchemaVersion);
    REQUIRE(again->connection() != nullptr);
    CHECK(again->connection()->execAndGet("PRAGMA application_id").getInt64() ==
          ks::library::kApplicationId);
}

TEST_CASE("Library writer: an up-to-date database isn't migrated again", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    {
        auto first = ks::library::open_writer(library, true);
        REQUIRE(first.has_value());
        REQUIRE(first->connection() != nullptr);
        first->connection()->exec("INSERT INTO music_folders (path, added_at) VALUES ('/m', 1)");
    }
    auto second = ks::library::open_writer(library, true);
    REQUIRE(second.has_value());
    REQUIRE(second->connection() != nullptr);
    CHECK(second->schema_version() == ks::library::kSchemaVersion);
    CHECK(second->connection()->execAndGet("SELECT count(*) FROM music_folders").getInt() == 1);
    CHECK(second->connection()->execAndGet("PRAGMA busy_timeout").getInt() == 5000);
}

TEST_CASE("Library writer: a negative version is someone else's", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    fs::create_directory(library);
    fs::permissions(library, fs::perms::owner_all, fs::perm_options::replace);
    {
        SQLite::Database db{(library / ks::library::kDatabaseName).string(),
                            SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
        db.exec("PRAGMA application_id = " + std::to_string(ks::library::kApplicationId));
        db.exec("PRAGMA user_version = -1");
    }

    const auto writer = ks::library::open_writer(library, true);
    REQUIRE(!writer.has_value());
    CHECK(writer.error().error == OpenError::NotOurs);
}

TEST_CASE("Library reader: no folder is an empty library, and creates nothing", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    const auto reader = ks::library::open_reader(library, true);
    REQUIRE(reader.has_value());
    CHECK(reader->connection() == nullptr);
    CHECK(reader->read_only());
    CHECK(reader->schema_version() == 0);
    CHECK(reader->backup() == ks::library::BackupOutcome::None);
    CHECK(!fs::exists(library));
}

TEST_CASE("Library reader: a folder without library.db is an empty library", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    fs::create_directory(library);
    fs::permissions(library, fs::perms::owner_all, fs::perm_options::replace);

    const auto reader = ks::library::open_reader(library, true);
    REQUIRE(reader.has_value());
    CHECK(reader->connection() == nullptr);
    CHECK(reader->schema_version() == 0);
    CHECK(fs::is_empty(library));
}

TEST_CASE("Library reader: a refused folder is a folder error", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    std::ofstream{library} << "not a folder\n";

    const auto reader = ks::library::open_reader(library, true);
    REQUIRE(!reader.has_value());
    CHECK(reader.error().error == OpenError::Folder);
    CHECK(reader.error().message.find(library.string()) != std::string::npos);
}

TEST_CASE("Library reader: no folder at all is a folder error", "[library]") {
    const auto reader = ks::library::open_reader(fs::path{}, false);
    REQUIRE(!reader.has_value());
    CHECK(reader.error().error == OpenError::Folder);
}

TEST_CASE("Library reader: at the program's version it reads, without the lock", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";

    auto writer = ks::library::open_writer(library, true);
    REQUIRE(writer.has_value());
    REQUIRE(writer->connection() != nullptr);
    writer->connection()->exec("INSERT INTO music_folders (path, added_at) VALUES ('/m', 1)");

    // The writer still holds the lock.
    auto reader = ks::library::open_reader(library, true);
    REQUIRE(reader.has_value());
    REQUIRE(reader->connection() != nullptr);
    CHECK(reader->read_only());
    CHECK(reader->schema_version() == ks::library::kSchemaVersion);
    CHECK(reader->connection()->execAndGet("SELECT count(*) FROM music_folders").getInt() == 1);
    CHECK(reader->connection()->execAndGet("PRAGMA busy_timeout").getInt() == 5000);
    CHECK(reader->connection()->execAndGet("PRAGMA foreign_keys").getInt() == 1);
    CHECK_THROWS_AS(reader->connection()->exec("DELETE FROM music_folders"), SQLite::Exception);
}

TEST_CASE("Library reader: an older version with the lock held names the holder", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    const std::vector<ks::library::Migration> two{
        {.version = 1, .sql = "CREATE TABLE t1 (x INTEGER);"},
        {.version = 2, .sql = "CREATE TABLE t2 (x INTEGER);"}};

    auto writer = ks::library::open_writer(library, true, std::chrono::system_clock::now(),
                                           std::span{two}.first(1));
    REQUIRE(writer.has_value());

    const auto reader =
        ks::library::open_reader(library, true, std::chrono::system_clock::now(), two);
    REQUIRE(!reader.has_value());
    CHECK(reader.error().error == OpenError::NeedsUpgrade);
    CHECK(reader.error().holder == ::getpid());
    CHECK(reader.error().message.find(std::to_string(::getpid())) != std::string::npos);
    CHECK(reader.error().message.find("upgrad") != std::string::npos);
}

TEST_CASE("Library reader: an older version with a failing migration fails", "[library]") {
    const TempDir dir;
    REQUIRE(!dir.path().empty());
    const fs::path library = dir.path() / "library";
    const std::vector<ks::library::Migration> two{
        {.version = 1, .sql = "CREATE TABLE t1 (x INTEGER);"},
        {.version = 2, .sql = "INSERT INTO nowhere VALUES (1);"}};
    {
        const auto writer = ks::library::open_writer(
            library, true, std::chrono::system_clock::now(), std::span{two}.first(1));
        REQUIRE(writer.has_value());
    }

    const auto reader =
        ks::library::open_reader(library, true, std::chrono::system_clock::now(), two);
    REQUIRE(!reader.has_value());
    CHECK(reader.error().error == OpenError::Migration);
    CHECK(reader.error().version == 2);
}
