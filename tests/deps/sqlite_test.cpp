// SPDX-License-Identifier: GPL-3.0-or-later
// Smoke test for SQLite and SQLiteCpp (ADR 0004 §6 and §7): the features the
// library database relies on are built in and work through SQLiteCpp.

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <sqlite3.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-sqlite-XXXXXX").string();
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

/// The titles a full-text query matches, best match first.
std::vector<std::string> search(SQLite::Database& db, const std::string& query) {
    SQLite::Statement statement{db, "SELECT title FROM search WHERE search MATCH ? ORDER BY rank"};
    statement.bind(1, query);
    std::vector<std::string> titles;
    while (statement.executeStep()) {
        titles.push_back(statement.getColumn(0).getString());
    }
    return titles;
}

} // namespace

TEST_CASE("SQLite: FTS5 is built in, and the library's pragmas hold", "[deps][sqlite]") {
    INFO("SQLite " << sqlite3_libversion());
    CHECK(sqlite3_libversion_number() >= 3'054'000);
    CHECK(sqlite3_compileoption_used("ENABLE_FTS5") == 1);

    const TempDir dir;
    REQUIRE_FALSE(dir.path().empty());
    const fs::path path = dir.path() / "library.db";
    SQLite::Database db{path.string(), SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};

    SECTION("WAL mode with synchronous=FULL") {
        CHECK(db.execAndGet("PRAGMA journal_mode=WAL").getString() == "wal");
        db.exec("PRAGMA synchronous=FULL");
        CHECK(db.execAndGet("PRAGMA synchronous").getInt() == 2);
    }

    SECTION("full-text search: diacritics, prefixes, AND, and VACUUM INTO") {
        db.exec("CREATE VIRTUAL TABLE search USING fts5(artist, title,"
                " tokenize = 'unicode61 remove_diacritics 2', prefix = '2 3')");
        {
            SQLite::Transaction transaction{db};
            SQLite::Statement insert{db, "INSERT INTO search (artist, title) VALUES (?, ?)"};
            const std::vector<std::pair<std::string, std::string>> rows{
                {"Beyoncé", "Halo"},
                {"Daft Punk", "One More Time"},
                {"Daft Punk", "Around the World"},
            };
            for (const auto& [artist, title] : rows) {
                insert.bind(1, artist);
                insert.bind(2, title);
                insert.exec();
                insert.reset();
            }
            transaction.commit();
        }

        CHECK(search(db, "beyonce") == std::vector<std::string>{"Halo"});
        CHECK(search(db, "BEYO*") == std::vector<std::string>{"Halo"});
        CHECK(search(db, "daft time") == std::vector<std::string>{"One More Time"});
        CHECK(search(db, "daft").size() == 2);
        CHECK(search(db, "nothing").empty());

        // A backup is a consistent copy that opens on its own.
        const fs::path backup = dir.path() / "backup.db";
        SQLite::Statement vacuum{db, "VACUUM INTO ?"};
        vacuum.bind(1, backup.string());
        vacuum.exec();
        SQLite::Database copy{backup.string(), SQLite::OPEN_READONLY};
        CHECK(copy.execAndGet("SELECT count(*) FROM search").getInt() == 3);
        CHECK(search(copy, "around") == std::vector<std::string>{"Around the World"});
    }
}
