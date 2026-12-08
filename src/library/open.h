// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: the checks that open_writer() and open_reader()
/// share (specs/library-core/spec.md requirements 10, 11, and 29).

#include <ks/library/database.h>

#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>

#include <expected>
#include <filesystem>
#include <string_view>

namespace ks::library::detail {

/// Turns an exception from SQLiteCpp about `file` into an OpenFailure:
/// NotADatabase for SQLITE_NOTADB, otherwise `error`. The message names the
/// file, says what was being done (`doing`), and gives SQLite's message.
[[nodiscard]] OpenFailure sqlite_failure(const std::filesystem::path& file, std::string_view doing,
                                         const SQLite::Exception& exception,
                                         OpenError error = OpenError::Database);

/// Reads the identity and version of the database `db`, opened from `file`,
/// without writing anything (requirements 10 and 11), and returns its
/// version. Refuses a file that isn't a SQLite database (NotADatabase),
/// someone else's database (NotOurs), and a version above `known`, the
/// program's (Newer). A database with `application_id` 0, `user_version` 0,
/// and no tables is new: version 0.
[[nodiscard]] std::expected<int, OpenFailure>
probe_identity(SQLite::Database& db, const std::filesystem::path& file, int known);

} // namespace ks::library::detail
