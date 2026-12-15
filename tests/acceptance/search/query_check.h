// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// What specs/search/spec.md requirements 3 and 8 allow a search to answer,
// for the fuzz target (search_query_fuzz.cpp) and for an ordinary test,
// which compiles and lints it in every preset. It uses no test framework.

#include <ks/library/search.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

namespace ks::search::test {

/// True if `text` is valid UTF-8: no stray continuation bytes, no truncated
/// or overlong sequences, no surrogates, nothing above U+10FFFF.
inline bool valid_utf8(std::string_view text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto byte = [&](std::size_t at) { return static_cast<std::uint8_t>(text[at]); };
        const std::uint8_t lead = byte(i);
        std::size_t length = 0;
        std::uint32_t point = 0;
        std::uint32_t least = 0;
        if (lead < 0x80U) {
            ++i;
            continue;
        }
        if ((lead & 0xE0U) == 0xC0U) {
            length = 2;
            point = lead & 0x1FU;
            least = 0x80U;
        } else if ((lead & 0xF0U) == 0xE0U) {
            length = 3;
            point = lead & 0x0FU;
            least = 0x800U;
        } else if ((lead & 0xF8U) == 0xF0U) {
            length = 4;
            point = lead & 0x07U;
            least = 0x10000U;
        } else {
            return false;
        }
        if (i + length > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < length; ++k) {
            const std::uint8_t next = byte(i + k);
            if ((next & 0xC0U) != 0x80U) {
                return false;
            }
            point = (point << 6U) | (next & 0x3FU);
        }
        if (point < least || point > 0x10FFFFU || (point >= 0xD800U && point <= 0xDFFFU)) {
            return false;
        }
        i += length;
    }
    return true;
}

/// True if `answer` is one that a search for `query`, with a limit in range,
/// may give: results, or BadQuery for exactly requirement 3's reasons; never
/// a database error, since the query never reaches FTS5 as its syntax.
inline bool
answer_allowed(std::string_view query,
               const std::expected<library::SearchResults, library::SearchFailure>& answer) {
    const bool bad = !valid_utf8(query) || query.size() > library::kMaxSearchQuerySize;
    if (answer) {
        return !bad && answer->files.size() <= library::kDefaultSearchLimit;
    }
    return bad && answer.error().error == library::SearchError::BadQuery;
}

} // namespace ks::search::test
