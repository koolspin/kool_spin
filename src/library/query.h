// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: splitting a search query into terms
/// (specs/search/spec.md requirements 4 and 5), and turning the terms into
/// an FTS5 `MATCH` expression through the index's tokenizer (requirements 6
/// to 8). The
/// query's validity (requirement 3) is query_problem() in
/// <ks/library/search.h>.

#include <SQLiteCpp/Database.h>
#include <sqlite3.h>

#include <cstdint>
#include <optional>
#include <span>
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

/// The index's own tokenizer (requirement 6): FTS5's `unicode61`, found
/// through the connection's `fts5_api` and created with the index's
/// arguments (`remove_diacritics 2`). Created for each search; it must not
/// outlive the connection it came from.
class Tokenizer {
public:
    /// Finds and creates the tokenizer. Throws SQLite::Exception if the
    /// connection has no FTS5 or no `unicode61`.
    explicit Tokenizer(const SQLite::Database& db);
    Tokenizer(const Tokenizer&) = delete;
    Tokenizer& operator=(const Tokenizer&) = delete;
    Tokenizer(Tokenizer&&) = delete;
    Tokenizer& operator=(Tokenizer&&) = delete;
    ~Tokenizer();

    /// `text`'s tokens, as a query's are tokenized (`FTS5_TOKENIZE_QUERY`),
    /// in order: lower case, without diacritics. Throws SQLite::Exception if
    /// the tokenizer fails.
    [[nodiscard]] std::vector<std::string> tokens(std::string_view text) const;

    /// The virtual machine's steps that finding the tokenizer took
    /// (`SELECT fts5(?1)`), for SearchResults::steps (requirement 12).
    [[nodiscard]] std::uint64_t steps() const noexcept { return steps_; }

private:
    fts5_tokenizer methods_{};
    Fts5Tokenizer* instance_ = nullptr;
    std::uint64_t steps_ = 0;
};

/// The `MATCH` expression for `terms` (requirements 6 to 8), built from
/// their tokens alone: each token double-quoted, with any `"` doubled; a
/// term's tokens one phrase whose last token is a prefix
/// (`"one" + "more" + "ti"*`), preceded by `<column> : (` and followed by
/// `)` for a filter; terms joined with ` AND `. Terms with no tokens are
/// dropped. No expression when none are left: the search matches every
/// file. Throws SQLite::Exception if the tokenizer fails.
[[nodiscard]] std::optional<std::string> match_expression(const Tokenizer& tokenizer,
                                                          std::span<const Term> terms);

} // namespace ks::library::detail
