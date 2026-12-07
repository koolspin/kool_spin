// SPDX-License-Identifier: GPL-3.0-or-later
// What the acceptance tests in tests/acceptance/library-core/ don't reach of
// open_writer(): the messages, and the odd identities.

#include <ks/library/database.h>

#include <ks/ipc/runtime_dir.h>
#include <ks/library/paths.h>

#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <utility>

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
