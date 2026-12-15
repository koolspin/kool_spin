// SPDX-License-Identifier: GPL-3.0-or-later
// A search's terms as an FTS5 `MATCH` expression (specs/search/spec.md
// requirements 6 to 8), on an in-memory database with migration 3's index.

#include <ks/library/database.h>

#include "query.h"
#include <SQLiteCpp/SQLiteCpp.h>
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using ks::library::detail::match_expression;
using ks::library::detail::split_terms;
using ks::library::detail::Tokenizer;

namespace {

/// An in-memory database with every migration's tables, migration 3's
/// index and triggers included.
SQLite::Database migrated() {
    SQLite::Database db{":memory:", SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE};
    for (const auto& migration : ks::library::migrations()) {
        db.exec(std::string{migration.sql});
    }
    db.exec("INSERT INTO music_folders (id, path, added_at) VALUES (1, '/music', 1)");
    return db;
}

struct Tags {
    std::string title;
    std::string artist;
    std::string album;
    std::string path;
};

void insert_file(SQLite::Database& db, const Tags& tags) {
    SQLite::Statement insert{
        db, "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, refused, "
            "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
            "grouping, year, track_number, bpm, initial_key) VALUES (1, ?1, 1, 1, 1, 1, 'r', "
            "?2, ?3, ?4, '', '', '', '', '', '', '', '', '', '', '')"};
    insert.bind(1, tags.path);
    insert.bind(2, tags.title);
    insert.bind(3, tags.artist);
    insert.bind(4, tags.album);
    insert.exec();
}

/// The expression for `query`, or "" for none.
std::string expression_for(SQLite::Database& db, std::string_view query) {
    const Tokenizer tokenizer{db};
    return match_expression(tokenizer, split_terms(query)).value_or("");
}

/// The titles of the files that `query` matches, in rowid order; every
/// title for a query with no expression.
std::vector<std::string> titles_matching(SQLite::Database& db, std::string_view query) {
    const Tokenizer tokenizer{db};
    const std::optional<std::string> expression = match_expression(tokenizer, split_terms(query));
    std::vector<std::string> titles;
    if (!expression) {
        SQLite::Statement all{db, "SELECT title FROM files ORDER BY id"};
        while (all.executeStep()) {
            titles.push_back(all.getColumn(0).getString());
        }
        return titles;
    }
    SQLite::Statement select{db, "SELECT f.title FROM files AS f WHERE f.id IN (SELECT rowid "
                                 "FROM files_search WHERE files_search MATCH ?1) ORDER BY f.id"};
    select.bind(1, *expression);
    while (select.executeStep()) {
        titles.push_back(select.getColumn(0).getString());
    }
    return titles;
}

using Titles = std::vector<std::string>;

} // namespace

TEST_CASE("match: the tokenizer folds case and diacritics", "[library]") {
    const SQLite::Database db = migrated();
    const Tokenizer tokenizer{db};
    CHECK(tokenizer.tokens("BEYONCÉ") == std::vector<std::string>{"beyonce"});
    CHECK(tokenizer.tokens("Beyoncé") == std::vector<std::string>{"beyonce"});
    CHECK(tokenizer.tokens("ac/dc") == std::vector<std::string>{"ac", "dc"});
    CHECK(tokenizer.tokens("One More  Time") == std::vector<std::string>{"one", "more", "time"});
    CHECK(tokenizer.tokens("12:30") == std::vector<std::string>{"12", "30"});
    CHECK(tokenizer.tokens("&").empty());
    CHECK(tokenizer.tokens("-").empty());
    CHECK(tokenizer.tokens("").empty());
    // Finding the tokenizer ran a statement, and its steps are counted.
    CHECK(tokenizer.steps() > 0);
}

TEST_CASE("match: the expression for each kind of term", "[library]") {
    SQLite::Database db = migrated();
    CHECK(expression_for(db, "daft") == R"("daft"*)");
    CHECK(expression_for(db, "Daft PUNK") == R"("daft"* AND "punk"*)");
    CHECK(expression_for(db, R"(daft "one more time" ac/dc)") ==
          R"("daft"* AND "one" + "more" + "time"* AND "ac" + "dc"*)");
    CHECK(expression_for(db, R"("one more ti)") == R"("one" + "more" + "ti"*)");
    CHECK(expression_for(db, R"("one more"time)") == R"("one" + "moretime"*)");
    CHECK(expression_for(db, R"(artist:"daft punk")") == R"(artist : ("daft" + "punk"*))");
    CHECK(expression_for(db, "ARTIST:x") == R"(artist : ("x"*))");
    CHECK(expression_for(db, "path:house") == R"(path : ("house"*))");
    CHECK(expression_for(db, "bpm:128") == R"("bpm" + "128"*)");
    CHECK(expression_for(db, "BEYONCÉ") == R"("beyonce"*)");
}

TEST_CASE("match: terms with no tokens are dropped", "[library]") {
    SQLite::Database db = migrated();
    CHECK(expression_for(db, "drum & bass") == R"("drum"* AND "bass"*)");
    CHECK(expression_for(db, "&").empty());
    CHECK(expression_for(db, "-").empty());
    CHECK(expression_for(db, R"(")").empty());
    CHECK(expression_for(db, R"("")").empty());
    CHECK(expression_for(db, "artist:").empty());
    CHECK(expression_for(db, "artist:&").empty());
    CHECK(expression_for(db, "").empty());
    CHECK(expression_for(db, " \t\r\n").empty());
}

TEST_CASE("match: the expressions find what they should", "[library]") {
    SQLite::Database db = migrated();
    insert_file(db, {.title = "One More Time",
                     .artist = "Daft Punk",
                     .album = "Discovery",
                     .path = "House/Daft Punk/01.flac"});
    insert_file(
        db, {.title = "Time for One More", .artist = "Someone", .album = "x", .path = "Pop/a.mp3"});
    insert_file(db, {.title = "Thunderstruck",
                     .artist = "AC/DC",
                     .album = "The Razors Edge",
                     .path = "Rock/b.mp3"});
    insert_file(db, {.title = "Back", .artist = "DC AC", .album = "y", .path = "Rock/c.mp3"});
    insert_file(
        db, {.title = "Halo", .artist = "Beyoncé", .album = "I Am", .path = "Deep House/d.mp3"});

    CHECK(titles_matching(db, "o") == Titles{"One More Time", "Time for One More"});
    CHECK(titles_matching(db, R"("one more time")") == Titles{"One More Time"});
    CHECK(titles_matching(db, R"("one more ti)") == Titles{"One More Time"});
    CHECK(titles_matching(db, "ac/dc") == Titles{"Thunderstruck"});
    CHECK(titles_matching(db, "beyonce") == Titles{"Halo"});
    CHECK(titles_matching(db, "path:house") == Titles{"One More Time", "Halo"});
    CHECK(titles_matching(db, "artist:daft") == Titles{"One More Time"});
    CHECK(titles_matching(db, "title:daft").empty());
    CHECK(titles_matching(db, "time one") == Titles{"One More Time", "Time for One More"});
    CHECK(titles_matching(db, "&").size() == 5);
}

TEST_CASE("match: FTS5's own syntax is only ever text", "[library]") {
    SQLite::Database db = migrated();
    insert_file(db,
                {.title = "Near a b", .artist = "OR", .album = "AND NOT", .path = "title/x.mp3"});
    for (const std::string_view query : {"NEAR(a b)", "a OR b",   "a AND NOT b", "{title}: a",
                                         "a*",        "^a",       "a + b",       R"(")",
                                         "(",         "*",        ":",           "title:NEAR(a",
                                         R"(""")",    R"(a"b"c)", "rank:a",      "files_search:a",
                                         "-a",        "AND",      "NOT",         "OR"}) {
        INFO(query);
        CHECK_NOTHROW(titles_matching(db, query));
    }
    CHECK(titles_matching(db, "NEAR(a b)") == Titles{"Near a b"});
    CHECK(titles_matching(db, "a OR b") == Titles{"Near a b"});
    CHECK(titles_matching(db, "a AND NOT b") == Titles{"Near a b"});
    CHECK(titles_matching(db, "{title}: a") == Titles{"Near a b"});
    CHECK(titles_matching(db, "^a") == Titles{"Near a b"});
}

TEST_CASE("match: the longest queries are still expressions FTS5 accepts", "[library]") {
    SQLite::Database db = migrated();
    insert_file(db, {.title = "a", .artist = "", .album = "", .path = "a.mp3"});
    // 512 one-letter terms, and one term of 512 tokens: the most a query of
    // 1,024 bytes can hold.
    std::string many_terms;
    std::string one_long_term;
    for (int i = 0; i < 512; ++i) {
        many_terms += "a ";
        one_long_term += "a/";
    }
    CHECK(titles_matching(db, many_terms) == Titles{"a"});
    CHECK(titles_matching(db, one_long_term).empty());
    CHECK(titles_matching(db, "artist:" + one_long_term.substr(0, 1000)).empty());
}
