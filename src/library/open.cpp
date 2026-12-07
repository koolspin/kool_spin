// SPDX-License-Identifier: GPL-3.0-or-later
#include "open.h"

#include <ks/library/database.h>

#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <sqlite3.h>

#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <string_view>
#include <utility>

namespace ks::library::detail {

OpenFailure sqlite_failure(const std::filesystem::path& file, std::string_view doing,
                           const SQLite::Exception& exception, OpenError error) {
    // Extended result codes keep the primary code in the low byte.
    if ((exception.getErrorCode() & 0xFF) == SQLITE_NOTADB) {
        return OpenFailure{.error = OpenError::NotADatabase,
                           .message = std::format("{} isn't a SQLite database", file.string()),
                           .holder = {},
                           .version = {}};
    }
    return OpenFailure{.error = error,
                       .message =
                           std::format("can't {} {}: {}", doing, file.string(), exception.what()),
                       .holder = {},
                       .version = {}};
}

std::expected<int, OpenFailure> probe_identity(SQLite::Database& db,
                                               const std::filesystem::path& file, int known) {
    std::int64_t id = 0;
    std::int64_t version = 0;
    std::int64_t objects = 0;
    try {
        id = db.execAndGet("PRAGMA application_id").getInt64();
        version = db.execAndGet("PRAGMA user_version").getInt64();
        objects = db.execAndGet("SELECT count(*) FROM sqlite_schema").getInt64();
    } catch (const SQLite::Exception& exception) {
        return std::unexpected{sqlite_failure(file, "read", exception)};
    }

    const auto not_ours = [&](std::string_view why) {
        return std::unexpected{OpenFailure{
            .error = OpenError::NotOurs,
            .message = std::format("{} isn't a kool_spin library: {}", file.string(), why),
            .holder = {},
            .version = {}}};
    };
    // SQLite stores application_id as a signed 32-bit integer; kApplicationId
    // fits in one, so it reads back unchanged.
    if (id == 0) {
        // Ours before migration 1 has run: nothing in it at all.
        if (objects != 0) {
            return not_ours("it has no application_id, and already has tables");
        }
        if (version != 0) {
            return not_ours(
                std::format("it has no application_id, and schema version {}", version));
        }
        return 0;
    }
    if (std::cmp_not_equal(id, kApplicationId)) {
        return not_ours(
            std::format("its application_id is {:#010x}", static_cast<std::uint32_t>(id)));
    }
    if (version < 0) {
        return not_ours(std::format("its schema version, {}, is negative", version));
    }
    if (version > known) {
        return std::unexpected{OpenFailure{
            .error = OpenError::Newer,
            .message =
                std::format("{} is at schema version {}, newer than this program's version {}: "
                            "it was written by a newer kool_spin",
                            file.string(), version, known),
            .holder = {},
            .version = static_cast<int>(version)}};
    }
    return static_cast<int>(version);
}

} // namespace ks::library::detail
