// SPDX-License-Identifier: GPL-3.0-or-later
// Searching the library (specs/search/spec.md requirements 3 to 13): the
// query's terms as an FTS5 `MATCH` expression, and the searchable files it
// matches, in artist and title order, capped.

#include <ks/library/search.h>

#include <ks/library/database.h>

#include "query.h"
#include "rows.h"
#include <SQLiteCpp/Database.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::library {

namespace {

/// The searchable files (requirement 9), with `?1`, the expression, if
/// `match`; in requirement 10's order, artists and titles by NOCASE, the
/// music folder's path and the file's by bytes; at most `?2` of them.
std::string search_sql(bool match) {
    return std::format(
        "SELECT {} FROM files AS f JOIN music_folders AS mf ON mf.id = f.folder_id "
        "WHERE f.missing_since IS NULL AND f.track_id IS NOT NULL{} "
        "ORDER BY f.artist = '', f.artist COLLATE NOCASE, f.title = '', f.title COLLATE NOCASE, "
        "mf.path COLLATE BINARY, f.path COLLATE BINARY "
        "LIMIT ?2",
        detail::kFileColumns,
        match ? " AND f.id IN (SELECT rowid FROM files_search WHERE files_search MATCH ?1)" : "");
}

SearchResults run(const SQLite::Database& db, std::string_view query, std::size_t limit) {
    SearchResults results;
    const detail::Tokenizer tokenizer{db};
    results.steps += static_cast<std::int64_t>(tokenizer.steps());
    const std::vector<detail::Term> terms = detail::split_terms(query);
    const std::optional<std::string> expression = detail::match_expression(tokenizer, terms);

    detail::Statement statement{db, search_sql(expression.has_value())};
    if (expression) {
        statement.bind(1, *expression);
    }
    // One more than the limit, so that `more` is known without a count.
    statement.bind(2, static_cast<std::int64_t>(limit) + 1);
    while (statement.step()) {
        if (results.files.size() == limit) {
            results.more = true;
            break;
        }
        results.files.push_back(detail::read_file(statement));
    }
    results.steps += statement.steps();
    return results;
}

} // namespace

std::expected<SearchResults, SearchFailure> search(const Database& database, std::string_view query,
                                                   std::size_t limit) {
    if (limit < 1 || limit > kMaxSearchLimit) {
        return std::unexpected{
            SearchFailure{.error = SearchError::BadQuery,
                          .message = std::format("the limit must be from 1 to {}, not {}",
                                                 kMaxSearchLimit, limit)}};
    }
    if (std::optional<std::string> problem = query_problem(query)) {
        return std::unexpected{
            SearchFailure{.error = SearchError::BadQuery, .message = std::move(*problem)}};
    }
    const SQLite::Database* const db = database.connection();
    if (db == nullptr) {
        // A reader that found no library: nothing to find.
        return SearchResults{};
    }
    try {
        return run(*db, query, limit);
    } catch (const std::exception& error) {
        return std::unexpected{
            SearchFailure{.error = SearchError::Database,
                          .message = std::format("can't search: {}", error.what())}};
    }
}

} // namespace ks::library
