// SPDX-License-Identifier: GPL-3.0-or-later
// Splitting a search query into terms, and checking that a query can be
// searched (specs/search/spec.md requirements 3 to 5).

#include "query.h"

#include <ks/library/search.h>

#include "walk.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ks::library {

namespace detail {

namespace {

constexpr std::array kColumns{
    std::pair{Column::Title, std::string_view{"title"}},
    std::pair{Column::Artist, std::string_view{"artist"}},
    std::pair{Column::Album, std::string_view{"album"}},
    std::pair{Column::Genre, std::string_view{"genre"}},
    std::pair{Column::Comment, std::string_view{"comment"}},
    std::pair{Column::Remixer, std::string_view{"remixer"}},
    std::pair{Column::Label, std::string_view{"label"}},
    std::pair{Column::Path, std::string_view{"path"}},
};

/// Requirement 4's separators: ASCII space, tab, newline, vertical tab, form
/// feed, and carriage return.
constexpr bool is_separator(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

constexpr char ascii_lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

std::string_view column_name(Column column) noexcept {
    for (const auto& [value, name] : kColumns) {
        if (value == column) {
            return name;
        }
    }
    return {};
}

std::optional<Column> column_named(std::string_view name) noexcept {
    for (const auto& [value, known] : kColumns) {
        if (std::ranges::equal(name, known, [](char a, char b) { return ascii_lower(a) == b; })) {
            return value;
        }
    }
    return std::nullopt;
}

std::vector<Term> split_terms(std::string_view query) {
    std::vector<Term> terms;
    // The term being read, if one has started, and what's known of it.
    std::optional<Term> term;
    bool quoted = false;    // inside a quotation
    bool saw_quote = false; // a `"` came earlier in this term
    bool saw_colon = false; // a `:` came earlier in this term
    for (const char c : query) {
        if (!quoted && is_separator(c)) {
            if (term) {
                terms.push_back(std::move(*term));
                term.reset();
            }
            continue;
        }
        if (!term) {
            term.emplace();
            saw_quote = false;
            saw_colon = false;
        }
        if (c == '"') {
            quoted = !quoted;
            saw_quote = true;
            continue;
        }
        if (c == ':' && !saw_colon) {
            saw_colon = true;
            // Without a quote before it, the text so far is the term's
            // source exactly, and may name a filter.
            if (!saw_quote) {
                if (const auto column = column_named(term->text)) {
                    term->column = column;
                    term->text.clear();
                    continue;
                }
            }
        }
        term->text.push_back(c);
    }
    if (term) {
        terms.push_back(std::move(*term));
    }
    return terms;
}

} // namespace detail

std::optional<std::string> query_problem(std::string_view query) {
    if (query.size() > kMaxSearchQuerySize) {
        return std::format("the query is {} bytes long; the most is {}", query.size(),
                           kMaxSearchQuerySize);
    }
    if (!detail::valid_utf8(query)) {
        return std::string{"the query isn't valid UTF-8"};
    }
    return std::nullopt;
}

} // namespace ks::library
