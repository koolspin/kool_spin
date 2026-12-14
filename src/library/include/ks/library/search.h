// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Searching the library (ADR 0004 §7, specs/search/spec.md requirements 3
/// to 13 and 17): a query of words, quoted phrases, and field filters,
/// matched through the FTS5 index `files_search`, and the searchable files
/// it finds, in artist and title order, capped.

#include <ks/library/database.h>
#include <ks/library/files.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library {

/// The longest query, in bytes (requirement 3).
inline constexpr std::size_t kMaxSearchQuerySize = 1024;

/// How many files a search returns unless it's told otherwise
/// (requirement 11).
inline constexpr std::size_t kDefaultSearchLimit = 200;

/// The most files a search may be asked for (requirement 11).
inline constexpr std::size_t kMaxSearchLimit = 1000;

/// Why a search failed.
enum class SearchError : std::uint8_t {
    /// The query isn't valid UTF-8, or is longer than kMaxSearchQuerySize;
    /// or the limit isn't from 1 to kMaxSearchLimit.
    BadQuery,
    /// An error from SQLite.
    Database,
};

struct SearchFailure {
    SearchError error = SearchError::Database;
    /// One line, without a prefix, that says what failed and why.
    std::string message;
};

/// What a search found.
struct SearchResults {
    /// The searchable files that match, in requirement 10's order, at most
    /// `limit` of them, with every column.
    std::vector<File> files;
    /// True if more files matched than `files` holds.
    bool more = false;
    /// The steps SQLite's virtual machine took for the search, summed over
    /// every statement it ran (requirement 12): the work it did, which tests
    /// count.
    std::int64_t steps = 0;
};

/// Why `query` would be refused (requirement 3): it's longer than
/// kMaxSearchQuerySize, or isn't valid UTF-8. One line, without a prefix; or
/// nothing if it can be searched. search() refuses such a query with
/// SearchError::BadQuery, and `ks-library search` with a usage error.
[[nodiscard]] std::optional<std::string> query_problem(std::string_view query);

/// Searches `database` for `query`, returning at most `limit` files
/// (requirements 3 to 13). An empty library that a reader found has no
/// files to find.
[[nodiscard]] std::expected<SearchResults, SearchFailure>
search(const Database& database, std::string_view query, std::size_t limit = kDefaultSearchLimit);

} // namespace ks::library
