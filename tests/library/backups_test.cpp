// SPDX-License-Identifier: GPL-3.0-or-later
// The backups' names and folder (specs/library-core/spec.md requirements 14,
// 15, and 17), through ks::library's private backups.h.

#include "backups.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ks::library::detail::BackupFile;
using ks::library::detail::BackupsFolder;

/// A new, empty directory, removed with everything in it at the end.
class TempDir {
public:
    TempDir() {
        std::string name = (fs::temp_directory_path() / "ks-backups-XXXXXX").string();
        if (::mkdtemp(name.data()) != nullptr) {
            path_ = fs::canonical(name);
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

// 2026-12-06T15:30:00Z
const std::chrono::sys_seconds kT0{1'796'571'000s};

void write_file(const fs::path& path) {
    std::ofstream out{path};
    out << "x";
}

std::optional<std::chrono::sys_seconds> parse(std::string_view name) {
    return ks::library::detail::parse_backup_name(name);
}

BackupFile at(std::chrono::sys_seconds time) {
    return BackupFile{.path = fs::path{ks::library::detail::backup_name(time)}, .time = time};
}

} // namespace

TEST_CASE("Library backups: names", "[library]") {
    using ks::library::detail::backup_name;
    CHECK(backup_name(kT0) == "library-20261206T153000Z.db");
    CHECK(backup_name(kT0 + 1s) == "library-20261206T153001Z.db");
    CHECK(ks::library::detail::backup_temporary_name(kT0) == "library-20261206T153000Z.db.tmp");
    CHECK(backup_name(std::chrono::sys_seconds{0s}) == "library-19700101T000000Z.db");

    CHECK(parse("library-20261206T153000Z.db") == kT0);
    CHECK(parse(backup_name(kT0 + 86'399s)) == kT0 + 86'399s);
    CHECK(parse("library-20240229T235959Z.db").has_value());

    // Anything else isn't a backup.
    for (const std::string_view name : {
             "library-today.db",
             "library-20261206T153000Z.db.tmp",
             "library-20261206T153000Z.db~",
             "xlibrary-20261206T153000Z.db",
             "library-20261206T153000.db",
             "library-20261206t153000Z.db",
             "library-20261206T153000z.db",
             "library-2026120T6153000Z.db",
             "library-202612061T53000Z.db",
             "library-2026-1206T153000Z.db",
             "library-+0261206T153000Z.db",
             "library-20261206T15300+Z.db",
             "library-20261206 153000Z.db",
             "library-20261306T153000Z.db",
             "library-20261200T153000Z.db",
             "library-20230229T153000Z.db",
             "library-20261131T153000Z.db",
             "library-20261206T243000Z.db",
             "library-20261206T156000Z.db",
             "library-20261206T153060Z.db",
             "library-.db",
             "",
         }) {
        INFO(name);
        CHECK_FALSE(parse(name).has_value());
    }
}

TEST_CASE("Library backups: temporary files", "[library]") {
    using ks::library::detail::is_backup_temporary_name;
    CHECK(is_backup_temporary_name("library-20261206T153000Z.db.tmp"));
    CHECK(is_backup_temporary_name("library-anything.db.tmp"));
    CHECK_FALSE(is_backup_temporary_name("library-20261206T153000Z.db"));
    CHECK_FALSE(is_backup_temporary_name("library.db.tmp"));
    CHECK_FALSE(is_backup_temporary_name("notes.db.tmp"));
    CHECK_FALSE(is_backup_temporary_name("library-x.db.tmp~"));
}

TEST_CASE("Library backups: when one is due", "[library]") {
    using ks::library::detail::backup_due;
    const std::vector<BackupFile> none;
    // A new database: never.
    CHECK_FALSE(backup_due(0, false, kT0, none));
    CHECK_FALSE(backup_due(0, true, kT0, none));
    CHECK(backup_due(1, false, kT0, none));

    const std::vector<BackupFile> recent{at(kT0 - 23h)};
    CHECK_FALSE(backup_due(1, false, kT0, recent));
    // A migration: whatever the time.
    CHECK(backup_due(1, true, kT0, recent));

    // The edges of [now - 24 h, now] count; outside them doesn't.
    CHECK_FALSE(backup_due(1, false, kT0, std::vector<BackupFile>{at(kT0 - 24h)}));
    CHECK_FALSE(backup_due(1, false, kT0, std::vector<BackupFile>{at(kT0)}));
    CHECK(backup_due(1, false, kT0, std::vector<BackupFile>{at(kT0 - 24h - 1s)}));
    // A backup dated in the future doesn't count.
    CHECK(backup_due(1, false, kT0, std::vector<BackupFile>{at(kT0 + 1s)}));
    CHECK(backup_due(1, false, kT0, std::vector<BackupFile>{at(kT0 + 24h)}));
    CHECK_FALSE(backup_due(2, false, kT0, std::vector<BackupFile>{at(kT0 + 24h), at(kT0 - 1h)}));
}

TEST_CASE("Library backups: which to remove", "[library]") {
    using ks::library::detail::backups_to_remove;
    std::vector<BackupFile> list;
    list.reserve(8);
    for (int n = 0; n < 8; ++n) {
        list.push_back(at(kT0 + (n * 25h)));
    }
    CHECK(backups_to_remove(std::span{list}.first(5)).empty());
    CHECK(backups_to_remove(std::vector<BackupFile>{}).empty());

    // In any order, by the time in the names: the three oldest go.
    const std::vector<BackupFile> shuffled{list[5], list[0], list[7], list[2],
                                           list[1], list[6], list[4], list[3]};
    std::vector<BackupFile> removed = backups_to_remove(shuffled);
    std::ranges::sort(removed, {}, &BackupFile::time);
    CHECK(removed == std::vector<BackupFile>{list[0], list[1], list[2]});
    CHECK(backups_to_remove(shuffled, 7) == std::vector<BackupFile>{list[0]});
}

TEST_CASE("Library backups: the folder", "[library]") {
    using ks::library::detail::scan_backups;
    const TempDir dir;
    const fs::path folder = dir.path() / "backups";

    SECTION("missing is empty") {
        const std::expected<BackupsFolder, std::error_code> found = scan_backups(folder);
        REQUIRE(found.has_value());
        CHECK(found->backups.empty());
        CHECK(found->temporaries.empty());
    }

    SECTION("not a folder is an error") {
        write_file(folder);
        CHECK_FALSE(scan_backups(folder).has_value());
    }

    SECTION("backups and temporaries, plain files only") {
        fs::create_directory(folder);
        const std::string newer = ks::library::detail::backup_name(kT0 + 25h);
        const std::string older = ks::library::detail::backup_name(kT0);
        write_file(folder / newer);
        write_file(folder / older);
        write_file(folder / "library-20261201T000000Z.db.tmp");
        write_file(folder / "notes.txt");
        write_file(folder / "library-today.db");
        // Not plain files: a link to a backup, and a folder with a backup's name.
        fs::create_symlink(folder / older, folder / ks::library::detail::backup_name(kT0 + 1s));
        fs::create_directory(folder / ks::library::detail::backup_name(kT0 + 2s));
        fs::create_symlink(folder / "notes.txt", folder / "library-link.db.tmp");

        const std::expected<BackupsFolder, std::error_code> found = scan_backups(folder);
        REQUIRE(found.has_value());
        const BackupsFolder empty;
        const BackupsFolder& got = found.value_or(empty);
        CHECK(got.backups == std::vector<BackupFile>{{.path = folder / older, .time = kT0},
                                                     {.path = folder / newer, .time = kT0 + 25h}});
        CHECK(got.temporaries == std::vector<fs::path>{folder / "library-20261201T000000Z.db.tmp"});
    }
}

namespace {

/// A database in `library` at `version`, with a table.
SQLite::Database make_database(const fs::path& library, int version) {
    fs::create_directories(library);
    SQLite::Database db{(library / "library.db").string(),
                        SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
    db.exec("CREATE TABLE t (x INTEGER)");
    db.exec("INSERT INTO t VALUES (42)");
    db.exec(std::format("PRAGMA user_version = {}", version));
    return db;
}

} // namespace

TEST_CASE("Library backups: making one", "[library]") {
    using ks::library::BackupOutcome;
    using ks::library::detail::back_up_if_due;
    using ks::library::detail::backup_name;
    const TempDir dir;

    SECTION("version 0 makes none, and creates no folder") {
        const fs::path library = dir.path() / "library";
        SQLite::Database db = make_database(library, 0);
        const auto step = back_up_if_due(db, library, 0, true, kT0);
        CHECK(step.outcome == BackupOutcome::None);
        CHECK_FALSE(fs::exists(library / "backups"));
    }

    SECTION("a quote in the path, and a private folder") {
        const fs::path library = dir.path() / "it's \"mine\"";
        SQLite::Database db = make_database(library, 1);
        const auto step = back_up_if_due(db, library, 1, false, kT0);
        REQUIRE(step.outcome == BackupOutcome::Made);
        const fs::path made = library / "backups" / backup_name(kT0);
        CHECK(step.path == std::optional<fs::path>{made});
        CHECK(!step.problem.has_value());
        CHECK((fs::status(library / "backups").permissions() & fs::perms::all) ==
              fs::perms::owner_all);
        SQLite::Database copy{made.string(), SQLite::OPEN_READONLY};
        CHECK(copy.execAndGet("SELECT x FROM t").getInt() == 42);
        CHECK(copy.execAndGet("PRAGMA integrity_check").getString() == "ok");
    }

    SECTION("one with the same name already there makes none") {
        const fs::path library = dir.path() / "library";
        SQLite::Database db = make_database(library, 1);
        const fs::path folder = library / "backups";
        fs::create_directory(folder);
        write_file(folder / backup_name(kT0));
        write_file(folder / "library-20261201T000000Z.db.tmp");
        // Due because a migration is coming, but this second has one.
        const auto step = back_up_if_due(db, library, 1, true, kT0);
        CHECK(step.outcome == BackupOutcome::None);
        CHECK(fs::file_size(folder / backup_name(kT0)) == 1);
        CHECK_FALSE(fs::exists(folder / "library-20261201T000000Z.db.tmp"));
        CHECK_FALSE(fs::exists(folder / (backup_name(kT0) + ".tmp")));
    }

    SECTION("a backups folder that is a symbolic link to one") {
        // Backups kept on another disk: the link is followed, and the backup
        // is made, not reported as failed.
        const fs::path library = dir.path() / "library";
        SQLite::Database db = make_database(library, 1);
        const fs::path elsewhere = dir.path() / "elsewhere";
        fs::create_directory(elsewhere);
        fs::create_directory_symlink(elsewhere, library / "backups");
        // Before a migration, where a failure would stop it.
        const auto step = back_up_if_due(db, library, 1, true, kT0);
        CHECK(step.outcome == BackupOutcome::Made);
        CHECK(!step.problem.has_value());
        CHECK(fs::is_symlink(library / "backups"));
        CHECK(fs::is_regular_file(elsewhere / backup_name(kT0)));
    }

    SECTION("a failure says why, and leaves no temporary file") {
        const fs::path library = dir.path() / "library";
        SQLite::Database db = make_database(library, 1);
        // A folder where the temporary file goes: VACUUM INTO can't write it.
        fs::create_directories(library / "backups" / (backup_name(kT0) + ".tmp") / "inside");
        const auto step = back_up_if_due(db, library, 1, false, kT0);
        CHECK(step.outcome == BackupOutcome::Failed);
        CHECK(!step.problem.value_or("").empty());
        CHECK_FALSE(fs::exists(library / "backups" / backup_name(kT0)));
    }
}
