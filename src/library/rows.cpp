// SPDX-License-Identifier: GPL-3.0-or-later
// Reading rows of `files` into Files, for list_files() and search().

#include "rows.h"

#include <ks/library/files.h>

#include <SQLiteCpp/Database.h>
#include <SQLiteCpp/Exception.h>
#include <sqlite3.h>

#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ks::library::detail {

namespace {

std::chrono::sys_seconds seconds(std::int64_t value) {
    return std::chrono::sys_seconds{std::chrono::seconds{value}};
}

int size_of(std::string_view text) {
    if (text.size() > static_cast<std::size_t>(INT_MAX)) {
        throw SQLite::Exception("the text is too long for SQLite", SQLITE_TOOBIG);
    }
    return static_cast<int>(text.size());
}

} // namespace

void Statement::Finalize::operator()(sqlite3_stmt* statement) const noexcept {
    ::sqlite3_finalize(statement);
}

Statement::Statement(const SQLite::Database& db, const std::string& sql) : db_{db.getHandle()} {
    sqlite3_stmt* raw = nullptr;
    const int result = ::sqlite3_prepare_v2(db_, sql.c_str(), size_of(sql), &raw, nullptr);
    statement_.reset(raw);
    if (result != SQLITE_OK) {
        throw SQLite::Exception(db_, result);
    }
    if (raw == nullptr) {
        throw SQLite::Exception("the statement is empty", SQLITE_MISUSE);
    }
}

void Statement::bind(int index, const std::string& text) {
    const int result =
        ::sqlite3_bind_text(statement_.get(), index, text.c_str(), size_of(text), SQLITE_TRANSIENT);
    if (result != SQLITE_OK) {
        throw SQLite::Exception(db_, result);
    }
}

void Statement::bind(int index, std::int64_t value) {
    const int result = ::sqlite3_bind_int64(statement_.get(), index, value);
    if (result != SQLITE_OK) {
        throw SQLite::Exception(db_, result);
    }
}

bool Statement::step() {
    const int result = ::sqlite3_step(statement_.get());
    if (result == SQLITE_ROW) {
        return true;
    }
    if (result == SQLITE_DONE) {
        return false;
    }
    throw SQLite::Exception(db_, result);
}

std::int64_t Statement::int64(int index) const noexcept {
    return ::sqlite3_column_int64(statement_.get(), index);
}

std::string_view Statement::text(int index) const noexcept {
    // sqlite3_column_text() first, then sqlite3_column_bytes(), as SQLite's
    // documentation says, so the size is the text's.
    const unsigned char* const data = ::sqlite3_column_text(statement_.get(), index);
    const int size = ::sqlite3_column_bytes(statement_.get(), index);
    if (data == nullptr || size <= 0) {
        return {};
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): SQLite's text is UTF-8 bytes.
    return {reinterpret_cast<const char*>(data), static_cast<std::size_t>(size)};
}

bool Statement::is_null(int index) const noexcept {
    return ::sqlite3_column_type(statement_.get(), index) == SQLITE_NULL;
}

std::int64_t Statement::steps() const noexcept {
    return ::sqlite3_stmt_status(statement_.get(), SQLITE_STMTSTATUS_VM_STEP, 0);
}

File read_file(const Statement& statement) {
    constexpr int kFirstTag = 11;
    File file{.id = statement.int64(0),
              .folder_id = statement.int64(1),
              .folder = std::string{statement.text(2)},
              .path = std::string{statement.text(3)},
              .size = statement.int64(4),
              .mtime_ns = statement.int64(5),
              .ctime_ns = statement.int64(6),
              .added_at = seconds(statement.int64(7)),
              .missing_since = std::nullopt,
              .track_id = std::nullopt,
              .refused = std::nullopt,
              .tags = {}};
    if (!statement.is_null(8)) {
        file.missing_since = seconds(statement.int64(8));
    }
    if (!statement.is_null(9)) {
        file.track_id = statement.int64(9);
    }
    if (!statement.is_null(10)) {
        file.refused = std::string{statement.text(10)};
    }
    int column = kFirstTag;
    for (std::string& tag : file.tags) {
        tag = statement.text(column);
        ++column;
    }
    return file;
}

} // namespace ks::library::detail
