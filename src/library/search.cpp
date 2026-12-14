// SPDX-License-Identifier: GPL-3.0-or-later
// Searching the library (specs/search/spec.md). A stub until the build loop
// writes it: every search fails.

#include <ks/library/search.h>

#include <cstddef>
#include <expected>
#include <string_view>

namespace ks::library {

std::expected<SearchResults, SearchFailure>
search(const Database& /*database*/, std::string_view /*query*/, std::size_t /*limit*/) {
    return std::unexpected{
        SearchFailure{.error = SearchError::Database, .message = "search isn't built yet"}};
}

} // namespace ks::library
