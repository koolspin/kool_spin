// SPDX-License-Identifier: GPL-3.0-or-later
// Searching the library (specs/search/spec.md requirements 3 to 13): the
// query's terms as an FTS5 `MATCH` expression, and the searchable files it
// matches, in artist and title order, capped; by one of two plans
// (search_plans.h).

#include <ks/library/search.h>

#include <ks/library/database.h>

#include "query.h"
#include "rows.h"
#include "search_plans.h"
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

namespace detail {

std::string search_sql(bool match, Plan plan) {
    // The searchable files (requirement 9), in requirement 10's order:
    // artists and titles by NOCASE, the music folder's path and the file's by
    // bytes. Each plan is pinned to its index. The walk reads `files_by_order`,
    // outermost (CROSS JOIN), so SQLite sorts only the ties on its keys. The
    // join must not read it: its ORDER BY matches the index, and walking all
    // of it would read every file rather than the few that match.
    const std::string_view files = plan == Plan::Join
                                       ? "files AS f NOT INDEXED JOIN"
                                       : "files AS f INDEXED BY files_by_order CROSS JOIN";
    return std::format(
        "SELECT {} FROM {} music_folders AS mf ON mf.id = f.folder_id "
        "WHERE f.missing_since IS NULL AND f.track_id IS NOT NULL{} "
        "ORDER BY f.artist = '', f.artist COLLATE NOCASE, f.title = '', f.title COLLATE NOCASE, "
        "mf.path COLLATE BINARY, f.path COLLATE BINARY "
        "LIMIT ?2",
        kFileColumns, files,
        match ? " AND f.id IN (SELECT rowid FROM files_search WHERE files_search MATCH ?1)" : "");
}

SearchResults run_search(const SQLite::Database& db, std::string_view query, std::size_t limit,
                         Plan plan) {
    SearchResults results;
    const Tokenizer tokenizer{db};
    results.steps += static_cast<std::int64_t>(tokenizer.steps());
    const std::vector<Term> terms = split_terms(query);
    const std::optional<std::string> expression = match_expression(tokenizer, terms);

    if (plan == Plan::Chosen) {
        plan = Plan::Walk;
        if (expression) {
            // The matches, counted on the index alone.
            Statement count{db, "SELECT count(*) FROM files_search WHERE files_search MATCH ?1"};
            count.bind(1, *expression);
            if (count.step() && count.int64(0) <= kWalkAbove) {
                plan = Plan::Join;
            }
            results.steps += count.steps();
        }
    }

    Statement statement{db, search_sql(expression.has_value(), plan)};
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
        results.files.push_back(read_file(statement));
    }
    results.steps += statement.steps();
    return results;
}

} // namespace detail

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
        return detail::run_search(*db, query, limit, detail::Plan::Chosen);
    } catch (const std::exception& error) {
        return std::unexpected{
            SearchFailure{.error = SearchError::Database,
                          .message = std::format("can't search: {}", error.what())}};
    }
}

} // namespace ks::library
