// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: splitting a search query into terms
/// (specs/search/spec.md requirements 4 and 5). Pure text handling; the
/// query's validity (requirement 3) is query_problem() in
/// <ks/library/search.h>.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library::detail {

/// An indexed field of `files_search` that a filter names (requirement 5).
enum class Column : std::uint8_t {
    Title,
    Artist,
    Album,
    Genre,
    Comment,
    Remixer,
    Label,
    Path,
};

/// The column's name in `files_search`, which is also its filter's name.
[[nodiscard]] std::string_view column_name(Column column) noexcept;

/// The column whose name is `name`, in any ASCII case, if there is one.
[[nodiscard]] std::optional<Column> column_named(std::string_view name) noexcept;

/// A piece of the query (requirement 4).
struct Term {
    /// The field a filter restricts the term to, if it has one.
    std::optional<Column> column;
    /// The term's text, without its quotes or its filter. May be empty.
    std::string text;

    friend bool operator==(const Term&, const Term&) = default;
};

/// Splits `query` into terms at ASCII whitespace outside double quotes,
/// dropping the quotes, and recognises field filters: a term whose text
/// before its first colon, with no `"` before that colon, is a filter's name
/// in any ASCII case. A quotation left open runs to the end. Terms whose
/// text is empty (`""`, `artist:`) are kept; tokenizing drops them.
[[nodiscard]] std::vector<Term> split_terms(std::string_view query);

} // namespace ks::library::detail
