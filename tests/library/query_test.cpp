// SPDX-License-Identifier: GPL-3.0-or-later
#include "query.h"

#include <ks/library/search.h>

#include <catch2/catch_test_macros.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

using ks::library::kMaxSearchQuerySize;
using ks::library::query_problem;
using ks::library::detail::Column;
using ks::library::detail::column_name;
using ks::library::detail::column_named;
using ks::library::detail::split_terms;
using ks::library::detail::Term;

namespace {

Term word(std::string text) {
    return Term{.column = std::nullopt, .text = std::move(text)};
}

Term filter(Column column, std::string text) {
    return Term{.column = column, .text = std::move(text)};
}

} // namespace

TEST_CASE("query: the size limit", "[library]") {
    CHECK(!query_problem("").has_value());
    CHECK(!query_problem(std::string(kMaxSearchQuerySize, 'a')).has_value());
    const std::string problem =
        query_problem(std::string(kMaxSearchQuerySize + 1, 'a')).value_or("");
    CHECK(problem.contains("1025 bytes"));
    CHECK(problem.contains("1024"));
    // Too long and not UTF-8: the size is reported, checked first.
    const std::string both =
        query_problem(std::string(kMaxSearchQuerySize + 1, '\xFF')).value_or("");
    CHECK(both.contains("bytes"));
}

TEST_CASE("query: UTF-8", "[library]") {
    CHECK(!query_problem("BEYONCÉ").has_value());
    CHECK(!query_problem("\xF0\x9F\x8E\xA7 headphones").has_value());
    using namespace std::string_view_literals;
    CHECK(!query_problem("control\x01\x7F and NUL\0"sv).has_value());
    for (const std::string_view bad : {
             std::string_view{"\xFF"},             // never valid
             std::string_view{"\xC0\xAF"},         // overlong '/'
             std::string_view{"\xE0\x80\xAF"},     // overlong '/'
             std::string_view{"\xED\xA0\x80"},     // surrogate U+D800
             std::string_view{"\xF4\x90\x80\x80"}, // U+110000
             std::string_view{"a\xC3"},            // truncated
             std::string_view{"\x80"},             // a lone continuation
         }) {
        CHECK(query_problem(bad).value_or("").contains("UTF-8"));
    }
}

TEST_CASE("query: column names", "[library]") {
    for (const auto column : {Column::Title, Column::Artist, Column::Album, Column::Genre,
                              Column::Comment, Column::Remixer, Column::Label, Column::Path}) {
        CHECK(column_named(column_name(column)) == column);
    }
    CHECK(column_name(Column::Remixer) == "remixer");
    CHECK(column_named("ARTIST") == Column::Artist);
    CHECK(column_named("PaTh") == Column::Path);
    CHECK(!column_named("bpm").has_value());
    CHECK(!column_named("artists").has_value());
    CHECK(!column_named("").has_value());
}

TEST_CASE("query: terms at whitespace outside quotes", "[library]") {
    CHECK(split_terms("").empty());
    CHECK(split_terms(" \t\n\v\f\r").empty());
    CHECK(split_terms(R"(daft "one more time" ac/dc)") ==
          std::vector{word("daft"), word("one more time"), word("ac/dc")});
    CHECK(split_terms("a\tb\rc\nd\ve\ff  g") ==
          std::vector{word("a"), word("b"), word("c"), word("d"), word("e"), word("f"), word("g")});
    // Quoted and unquoted parts make one term.
    CHECK(split_terms(R"("one more"time)") == std::vector{word("one moretime")});
    CHECK(split_terms(R"(x"a b"y z)") == std::vector{word("xa by"), word("z")});
    // Whitespace inside quotes is kept, tabs included.
    CHECK(split_terms("\"a\tb\"") == std::vector{word("a\tb")});
    // Non-ASCII whitespace isn't a separator.
    CHECK(split_terms("a\xC2\xA0") == std::vector{word("a\xC2\xA0")});
}

TEST_CASE("query: an open quotation runs to the end", "[library]") {
    CHECK(split_terms(R"("one more ti)") == std::vector{word("one more ti")});
    CHECK(split_terms(R"(daft "punk  )") == std::vector{word("daft"), word("punk  ")});
    CHECK(split_terms("\"") == std::vector{word("")});
    CHECK(split_terms(R"("")") == std::vector{word("")});
    CHECK(split_terms(R"(a "" b)") == std::vector{word("a"), word(""), word("b")});
}

TEST_CASE("query: field filters", "[library]") {
    CHECK(split_terms(R"(artist:"daft punk")") == std::vector{filter(Column::Artist, "daft punk")});
    CHECK(split_terms("ARTIST:x") == std::vector{filter(Column::Artist, "x")});
    CHECK(split_terms("Title:one") == std::vector{filter(Column::Title, "one")});
    CHECK(split_terms("album:a genre:g comment:c remixer:r label:l path:p") ==
          std::vector{filter(Column::Album, "a"), filter(Column::Genre, "g"),
                      filter(Column::Comment, "c"), filter(Column::Remixer, "r"),
                      filter(Column::Label, "l"), filter(Column::Path, "p")});
    CHECK(split_terms("path:Deep House/2019") ==
          std::vector{filter(Column::Path, "Deep"), word("House/2019")});
    // A filter with no text is kept, empty.
    CHECK(split_terms("artist:") == std::vector{filter(Column::Artist, "")});
    // Only the first colon names a filter; later ones are text.
    CHECK(split_terms("artist:a:b") == std::vector{filter(Column::Artist, "a:b")});
    CHECK(split_terms("bpm:artist:x") == std::vector{word("bpm:artist:x")});
}

TEST_CASE("query: text before a colon that isn't a filter", "[library]") {
    CHECK(split_terms("12:30") == std::vector{word("12:30")});
    CHECK(split_terms("bpm:128") == std::vector{word("bpm:128")});
    CHECK(split_terms("xartist:y") == std::vector{word("xartist:y")});
    CHECK(split_terms(":x") == std::vector{word(":x")});
    // A quote before the colon: not a filter, and the quotes are dropped.
    CHECK(split_terms(R"(art"ist":x)") == std::vector{word("artist:x")});
    CHECK(split_terms(R"("artist:x")") == std::vector{word("artist:x")});
    CHECK(split_terms(R"("artist":x)") == std::vector{word("artist:x")});
}
