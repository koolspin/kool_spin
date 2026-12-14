// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: search()'s two plans (specs/search/plan.md,
/// task 6), exposed so that tests can run each and check that they agree.
///
/// - The walk reads `files_by_order`, the index in requirement 10's order,
///   keeping the files the expression matches, and sorts only the ties on
///   the leading keys by folder and path. It suits a query that matches many
///   files, and the empty query, which matches them all.
/// - The join drives from the expression's matches, looked up by rowid, and
///   sorts them. It suits a query that matches few files.
///
/// Both give the same files in the same order; only their speed differs.

#include <ks/library/search.h>

#include <SQLiteCpp/Database.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ks::library::detail {

enum class Plan : std::uint8_t {
    /// The walk if the expression matches more than kWalkAbove files, or
    /// there is no expression; otherwise the join.
    Chosen,
    Walk,
    Join,
};

/// The match count above which Plan::Chosen walks the order index: the
/// reference implementation's tuning value, not a requirement.
inline constexpr std::int64_t kWalkAbove = 3'000;

/// The statement for `plan` (Walk or Join): the searchable files, with `?1`,
/// the expression, if `match`, in requirement 10's order, at most `?2`.
[[nodiscard]] std::string search_sql(bool match, Plan plan);

/// search() on a connection, with `query` and `limit` already checked.
/// Throws SQLite::Exception on SQLite's errors.
[[nodiscard]] SearchResults run_search(const SQLite::Database& db, std::string_view query,
                                       std::size_t limit, Plan plan);

} // namespace ks::library::detail
