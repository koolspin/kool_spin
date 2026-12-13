// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/library-core/spec.md: a writer killed at any
// moment leaves the database consistent (requirement 30). The helper program
// writes; the test kills it with SIGKILL at random moments, then checks.

#include <ks/library/database.h>

#include "library_support.h"
#include "test_migrations.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace ks::library_core::test;
using ks::library::open_writer;

/// The random numbers' seed, shown with any failure.
std::uint32_t seed() {
    static const std::uint32_t kSeed = std::random_device{}();
    return kSeed;
}

/// How many kills must land while the helper is working, and how many
/// attempts may be made to land them.
constexpr int kKills = 20;
constexpr int kAttempts = 60;

/// How many unkilled runs time the work.
constexpr int kTimings = 3;

/// The largest number among `lines` that are numbers.
std::int64_t last_number(const std::string& out) {
    std::int64_t last = 0;
    for (const std::string& line : lines_of(out)) {
        if (!line.empty() &&
            std::ranges::all_of(line, [](char c) { return c >= '0' && c <= '9'; })) {
            last = std::max<std::int64_t>(last, std::stoll(line));
        }
    }
    return last;
}

/// How long the helper takes from `start` to ending, unkilled. A shared
/// machine can pause a process for hundreds of milliseconds, which only ever
/// makes a run longer, so callers take the shortest of several.
std::chrono::microseconds timed(const fs::path& scratch, const std::vector<std::string>& args) {
    Helper helper{scratch, args};
    REQUIRE(helper.printed("start"));
    const auto begin = std::chrono::steady_clock::now();
    const int status = helper.wait().value_or(-1);
    CAPTURE(helper.err());
    REQUIRE(status == 0);
    REQUIRE(helper.printed("done"));
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() -
                                                                 begin);
}

/// Runs the helper with `args`, and kills it a random time, up to `window`,
/// after it prints `start`. True if it was still running when killed.
///
/// If it had already ended, its work took less than that delay, whatever
/// share of the time `timed()` measured went to starting up or ending, so
/// `window` shrinks to the delay, and later kills land during the work.
bool killed_during(const fs::path& scratch, const std::vector<std::string>& args,
                   std::chrono::microseconds& window, std::mt19937& random) {
    Helper helper{scratch, args};
    REQUIRE(helper.printed("start"));
    std::uniform_int_distribution<std::int64_t> pick{0, window.count()};
    const std::chrono::microseconds delay{pick(random)};
    std::this_thread::sleep_for(delay);
    const int status = helper.kill().value_or(-1);
    CAPTURE(helper.err());
    REQUIRE((status == 0 || status == 128 + SIGKILL));
    if (status == 0) {
        window = delay;
        return false;
    }
    return true;
}

} // namespace

TEST_CASE("Library: killed mid-write", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path library = dir.path() / "library";
    const std::vector<ks::library::Migration> list = with_rows();
    std::mt19937 random{seed()};
    CAPTURE(seed());

    for (int round = 0; round < 50; ++round) {
        CAPTURE(round);
        std::int64_t reported = 0;
        {
            Helper writer{scratch, {"write", library.string()}};
            REQUIRE(writer.printed("ready"));
            std::uniform_int_distribution<int> delay{0, 150};
            std::this_thread::sleep_for(std::chrono::milliseconds{delay(random)});
            REQUIRE(writer.kill().has_value());
            CAPTURE(writer.err());
            reported = last_number(writer.out());
        }

        // The lock died with the writer: the next one opens at once.
        std::expected<ks::library::Database, ks::library::OpenFailure> db =
            open_writer(library, true, std::chrono::system_clock::now(), list);
        REQUIRE(db.has_value());
        SQLite::Database& connection = *db->connection();
        CHECK(connection.execAndGet("PRAGMA integrity_check").getString() == "ok");

        // Every transaction is all there or not there, they run 1 to the
        // last without a gap, and every one the writer reported is there.
        SQLite::Statement batches{connection, "SELECT batch, count(*) FROM test_rows "
                                              "GROUP BY batch ORDER BY batch"};
        std::int64_t expected = 1;
        while (batches.executeStep()) {
            CHECK(batches.getColumn(0).getInt64() == expected);
            CHECK(batches.getColumn(1).getInt() == 1'000);
            ++expected;
        }
        const std::int64_t last = expected - 1;
        CHECK(last >= reported);
    }
}

TEST_CASE("Library: killed mid-migration", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    std::mt19937 random{seed()};
    CAPTURE(seed());

    // How long one takes, unkilled; and that it works.
    auto window = std::chrono::microseconds::max();
    for (int run = 0; run < kTimings; ++run) {
        CAPTURE(run);
        const fs::path timing = dir.path() / ("timing-" + std::to_string(run));
        create_library(timing);
        window = std::min(window, timed(scratch, {"migrate", timing.string()}));
        CHECK(query_int(timing / "library.db", "PRAGMA user_version") == kNext);
        CHECK(query_int(timing / "library.db", "SELECT count(*) FROM test_rows") == kSlowRows);
    }
    const std::chrono::microseconds shortest = window;

    int during = 0;
    for (int attempt = 0; attempt < kAttempts && during < kKills; ++attempt) {
        CAPTURE(attempt);
        const fs::path library = dir.path() / ("library-" + std::to_string(attempt));
        create_library(library);
        if (killed_during(scratch, {"migrate", library.string()}, window, random)) {
            ++during;
        }
        const fs::path file = library / "library.db";
        // Opened read-write, so that SQLite recovers what the writer left.
        CHECK(query_text(file, "PRAGMA integrity_check") == "ok");
        const std::int64_t version = query_int(file, "PRAGMA user_version");
        CAPTURE(version);
        REQUIRE((version == kProgram || version == kNext));
        SQLite::Database db{file.string(), SQLite::OPEN_READONLY};
        if (version == kProgram) {
            CHECK(!has_table(db, "test_rows"));
        } else {
            CHECK(db.execAndGet("SELECT count(*) FROM test_rows").getInt() == kSlowRows);
        }
    }
    CAPTURE(shortest.count(), window.count());
    CHECK(during == kKills);
}

TEST_CASE("Library: killed mid-backup", "[library-core]") {
    const TempDir dir;
    const fs::path scratch = dir.path() / "scratch";
    make_folder(scratch);
    const fs::path library = dir.path() / "library";
    std::mt19937 random{seed()};
    CAPTURE(seed());

    // About 50 MB to copy.
    create_library(library, kT0);
    {
        SQLite::Database db{(library / "library.db").string(), SQLite::OPEN_READWRITE};
        db.exec("CREATE TABLE padding (b BLOB NOT NULL)");
        db.exec("WITH RECURSIVE c(n) AS (SELECT 1 UNION ALL SELECT n + 1 FROM c WHERE n < 800) "
                "INSERT INTO padding SELECT randomblob(65536) FROM c");
    }
    // Two days apart, so that every backup is due.
    const auto clock_at = [](int n) { return kT0 + std::chrono::days{2 * n}; };
    const auto day_argument = [&](int n) {
        return std::to_string(clock_at(n).time_since_epoch().count());
    };

    auto window = std::chrono::microseconds::max();
    for (int run = 0; run < kTimings; ++run) {
        CAPTURE(run);
        window =
            std::min(window, timed(scratch, {"backup", library.string(), day_argument(1 + run)}));
    }
    REQUIRE(backups(library).size() == kTimings);
    const std::chrono::microseconds shortest = window;

    int during = 0;
    for (int attempt = 0; attempt < kAttempts && during < kKills; ++attempt) {
        CAPTURE(attempt);
        if (killed_during(scratch,
                          {"backup", library.string(), day_argument(1 + kTimings + attempt)},
                          window, random)) {
            ++during;
        }
        // No backup is ever damaged.
        for (const std::string& name : backups(library)) {
            CAPTURE(name);
            CHECK(integrity(library / "backups" / name) == "ok");
        }
    }
    CAPTURE(shortest.count(), window.count());
    CHECK(during == kKills);

    // The next backup clears what the killed ones left.
    constexpr int kLast = 1 + kTimings + kAttempts;
    static_cast<void>(timed(scratch, {"backup", library.string(), day_argument(kLast)}));
    CHECK(ending_with(library / "backups", ".tmp").empty());
    CHECK(ending_with(library, ".tmp").empty());
    CHECK(backups(library).size() <= 5);
    CHECK(backups(library).back() == backup_name(clock_at(kLast)));
}
