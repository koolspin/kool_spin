// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/search/spec.md: the query (requirements 3 to 8),
// the results (requirements 9 to 13), and that a search uses the index
// (requirement 12), on libraries whose rows the tests write.

#include <ks/library/search.h>

#include <ks/library/database.h>
#include <ks/library/files.h>
#include <ks/library/folders.h>

#include "generator.h"
#include "query_check.h"
#include "search_support.h"
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <future>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using ks::library_core::test::at;
using ks::library_core::test::kT0;
using ks::library_core::test::TempDir;
using ks::search::test::Row;
using ks::search::test::SearchLibrary;
using Paths = std::set<std::string>;

/// True if a search for `query` was refused as a bad query.
bool refused(const SearchLibrary& lib, std::string_view query,
             std::size_t limit = ks::library::kDefaultSearchLimit) {
    const std::expected<ks::library::SearchResults, ks::library::SearchFailure> results =
        lib.find(query, limit);
    CAPTURE(results ? std::string{} : results.error().message);
    return !results && results.error().error == ks::library::SearchError::BadQuery &&
           !results.error().message.empty() && !results.error().message.contains('\n');
}

} // namespace

TEST_CASE("Search: words", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "French/Daft Punk - One More Time.mp3",
            .title = "One More Time",
            .artist = "Daft Punk",
            .album = "Discovery",
            .genre = "House"},
        Row{.path = "Pop/halo.flac",
            .title = "Halo",
            .artist = "Beyoncé",
            .album = "I Am... Sasha Fierce",
            .genre = "Pop"},
        Row{.path = "Deep House/2019/porcelain.mp3",
            .title = "Porcelain",
            .artist = "Moby",
            .album = "Play",
            .genre = "Electronica",
            .comment = "chill opener"},
        Row{.path = "misc/around.mp3",
            .title = "Around the World",
            .artist = "Daft Punk",
            .album = "Homework",
            .genre = "House"},
        Row{.path = "misc/something.mp3",
            .title = "Something",
            .artist = "Someone",
            .remixer = "Todd Terry",
            .label = "Strictly Rhythm"},
        Row{.path = "misc/cover.mp3", .title = "Halo Cover", .artist = "Beyonce Tribute"},
    });

    // A word, in any indexed field, the path's folders included.
    CHECK(lib.paths("discovery") == Paths{"French/Daft Punk - One More Time.mp3"});
    CHECK(lib.paths("electronica") == Paths{"Deep House/2019/porcelain.mp3"});
    CHECK(lib.paths("opener") == Paths{"Deep House/2019/porcelain.mp3"});
    CHECK(lib.paths("terry") == Paths{"misc/something.mp3"});
    CHECK(lib.paths("strictly") == Paths{"misc/something.mp3"});
    CHECK(lib.paths("deep") == Paths{"Deep House/2019/porcelain.mp3"});
    CHECK(lib.paths("2019") == Paths{"Deep House/2019/porcelain.mp3"});
    CHECK(lib.paths("french") == Paths{"French/Daft Punk - One More Time.mp3"});

    // The start of a word, from one letter.
    CHECK(lib.paths("d") == Paths{"French/Daft Punk - One More Time.mp3",
                                  "Deep House/2019/porcelain.mp3", "misc/around.mp3"});
    CHECK(lib.paths("daf") == Paths{"French/Daft Punk - One More Time.mp3", "misc/around.mp3"});
    CHECK(lib.paths("porc") == Paths{"Deep House/2019/porcelain.mp3"});

    // Two words: both, in any order and any fields.
    CHECK(lib.paths("daft one") == Paths{"French/Daft Punk - One More Time.mp3"});
    CHECK(lib.paths("one daft") == Paths{"French/Daft Punk - One More Time.mp3"});
    CHECK(lib.paths("discovery one") == Paths{"French/Daft Punk - One More Time.mp3"});
    CHECK(lib.paths("daft homework") == Paths{"misc/around.mp3"});
    CHECK(lib.paths("daft moby").empty());

    // Case and diacritics, both ways.
    const Paths beyonce{"Pop/halo.flac", "misc/cover.mp3"};
    CHECK(lib.paths("beyonce") == beyonce);
    CHECK(lib.paths("BEYONCÉ") == beyonce);
    CHECK(lib.paths("Beyoncé") == beyonce);
    CHECK(lib.paths("beyoncé tribute") == Paths{"misc/cover.mp3"});
    CHECK(lib.paths("DAFT PUNK").size() == 2);

    // A word no file holds.
    CHECK(lib.paths("zzzz").empty());
}

TEST_CASE("Search: phrases", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "a.mp3", .title = "One More Time"},
        Row{.path = "b.mp3", .title = "Time for One More"},
        Row{.path = "c.mp3", .title = "Thunderstruck", .artist = "AC/DC"},
        Row{.path = "d.mp3", .title = "Backwards", .artist = "DC AC"},
        Row{.path = "e.mp3", .title = "One Moretime"},
    });

    CHECK(lib.paths("\"one more time\"") == Paths{"a.mp3"});
    // A quote left open runs to the end, and the last word is a prefix.
    CHECK(lib.paths("\"one more ti") == Paths{"a.mp3"});
    CHECK(lib.paths("\"one more\"") == Paths{"a.mp3", "b.mp3", "e.mp3"});
    CHECK(lib.paths("\"time for\"") == Paths{"b.mp3"});
    CHECK(lib.paths("\"for time\"").empty());
    // Punctuation joins words into a phrase.
    CHECK(lib.paths("ac/dc") == Paths{"c.mp3"});
    CHECK(lib.paths("AC-DC") == Paths{"c.mp3"});
    CHECK(lib.paths("ac dc") == Paths{"c.mp3", "d.mp3"});
    // Quoted and unquoted parts make one term.
    CHECK(lib.paths("\"one more\"time") == Paths{"e.mp3"});
    // A phrase and a word.
    // e.mp3 has "one more" as a phrase, but no word that starts with "time".
    CHECK(lib.paths("\"one more\" time") == Paths{"a.mp3", "b.mp3"});
    CHECK(lib.paths("\"one more\" for") == Paths{"b.mp3"});
}

TEST_CASE("Search: field filters", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "misc/1.mp3", .title = "Zephyr"},
        Row{.path = "misc/2.mp3", .artist = "Zephyr"},
        Row{.path = "misc/3.mp3", .album = "Zephyr"},
        Row{.path = "misc/4.mp3", .genre = "Zephyr"},
        Row{.path = "misc/5.mp3", .comment = "zephyr"},
        Row{.path = "misc/6.mp3", .remixer = "Zephyr"},
        Row{.path = "misc/7.mp3", .label = "Zephyr"},
        Row{.path = "Zephyr/8.mp3"},
    });
    CHECK(lib.paths("zephyr").size() == 8);
    CHECK(lib.paths("title:zephyr") == Paths{"misc/1.mp3"});
    CHECK(lib.paths("artist:zephyr") == Paths{"misc/2.mp3"});
    CHECK(lib.paths("album:zephyr") == Paths{"misc/3.mp3"});
    CHECK(lib.paths("genre:zephyr") == Paths{"misc/4.mp3"});
    CHECK(lib.paths("comment:zephyr") == Paths{"misc/5.mp3"});
    CHECK(lib.paths("remixer:zephyr") == Paths{"misc/6.mp3"});
    CHECK(lib.paths("label:zephyr") == Paths{"misc/7.mp3"});
    CHECK(lib.paths("path:zephyr") == Paths{"Zephyr/8.mp3"});
    // The field's name in any ASCII case; the word a prefix.
    CHECK(lib.paths("ARTIST:zephyr") == Paths{"misc/2.mp3"});
    CHECK(lib.paths("Artist:Zeph") == Paths{"misc/2.mp3"});
    // A filtered term and an unfiltered one.
    CHECK(lib.paths("path:misc zephyr").size() == 7);
    CHECK(lib.paths("path:misc label:zephyr") == Paths{"misc/7.mp3"});

    SearchLibrary more;
    more.add(std::vector<Row>{
        Row{.path = "x.mp3", .artist = "Daft Punk"},
        Row{.path = "y.mp3", .artist = "Punk Daft"},
        Row{.path = "z.mp3", .title = "Daft Punk Tribute", .artist = "Someone"},
        Row{.path = "Deep House/h.mp3", .title = "In a Folder"},
        Row{.path = "g.mp3", .title = "Tagged", .genre = "House"},
        Row{.path = "t.mp3", .title = "12:30 Rendezvous"},
        Row{.path = "c.mp3", .title = "Commented", .comment = "bpm 128"},
        Row{.path = "b.mp3", .title = "Has a BPM tag", .bpm = "128"},
    });
    // A phrase in a field.
    CHECK(more.paths("artist:\"daft punk\"") == Paths{"x.mp3"});
    CHECK(more.paths("artist:daft punk") == Paths{"x.mp3", "y.mp3"});
    // The path, with its folders.
    CHECK(more.paths("path:house") == Paths{"Deep House/h.mp3"});
    CHECK(more.paths("genre:house") == Paths{"g.mp3"});
    // Anything else before a colon is text; the bpm tag isn't indexed.
    CHECK(more.paths("12:30") == Paths{"t.mp3"});
    CHECK(more.paths("bpm:128") == Paths{"c.mp3"});
}

TEST_CASE("Search: terms with no tokens", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "a.mp3", .title = "Liquid", .genre = "Drum & Bass"},
        Row{.path = "b.mp3", .title = "Solid", .genre = "Drum Machine Bass"},
        Row{.path = "c.mp3", .title = "Gas", .genre = "Ambient"},
    });
    const Paths all{"a.mp3", "b.mp3", "c.mp3"};
    CHECK(lib.paths("drum & bass") == Paths{"a.mp3", "b.mp3"});
    CHECK(lib.paths("\"drum & bass\"") == Paths{"a.mp3"});
    CHECK(lib.paths("& liquid") == Paths{"a.mp3"});
    CHECK(lib.paths("&") == all);
    CHECK(lib.paths("-") == all);
    CHECK(lib.paths("\"") == all);
    CHECK(lib.paths("\"\"") == all);
    CHECK(lib.paths("artist:") == all);
    CHECK(lib.paths("title:&") == all);
    CHECK(lib.paths("") == all);
    CHECK(lib.paths("   \t ") == all);
}

TEST_CASE("Search: only searchable files", "[search]") {
    SearchLibrary lib;
    const std::vector<std::int64_t> ids = lib.add(std::vector<Row>{
        Row{.path = "present.mp3", .title = "Searchable Song"},
        Row{.path = "missing.mp3", .title = "Searchable Song", .state = Row::State::Missing},
        Row{.path = "searchable.mp3", .title = "Searchable Song", .state = Row::State::Refused},
    });
    CHECK(lib.paths("searchable") == Paths{"present.mp3"});
    CHECK(lib.paths("song") == Paths{"present.mp3"});
    CHECK(lib.paths("") == Paths{"present.mp3"});

    // Back again.
    lib.exec("UPDATE files SET missing_since = NULL WHERE id = " + std::to_string(ids.at(1)));
    CHECK(lib.paths("searchable") == Paths{"missing.mp3", "present.mp3"});

    // What's returned is the file, with every column.
    const ks::library::SearchResults results = lib.found("present");
    REQUIRE(results.files.size() == 1);
    const ks::library::File& file = results.files.front();
    CHECK(file.id == ids.at(0));
    CHECK(file.folder == lib.folder("music").string());
    CHECK(file.path == "present.mp3");
    CHECK(file.track_id.has_value());
    CHECK_FALSE(file.refused.has_value());
    CHECK_FALSE(file.missing_since.has_value());
    CHECK(file.size == 1000);
    CHECK(file.added_at == kT0);
    CHECK(file.tags.at(static_cast<std::size_t>(ks::ipc::TagField::Title)) == "Searchable Song");
}

TEST_CASE("Search: order and cap", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.folder = "a", .path = "1.mp3", .title = "x", .artist = "beta"},
        Row{.folder = "a", .path = "2.mp3", .title = "y", .artist = "Alpha"},
        Row{.folder = "a", .path = "3.mp3", .title = "x", .artist = "alpha"},
        Row{.folder = "a", .path = "4.mp3", .title = "a", .artist = ""},
        Row{.folder = "b", .path = "5.mp3", .title = "Same", .artist = "Gamma"},
        Row{.folder = "a", .path = "6.mp3", .title = "Same", .artist = "Gamma"},
        Row{.folder = "a", .path = "0.mp3", .title = "Same", .artist = "Gamma"},
        Row{.folder = "a", .path = "8.mp3", .title = "", .artist = "Zeta"},
        Row{.folder = "a", .path = "9.mp3", .title = "t", .artist = "Zeta"},
        Row{.folder = "a", .path = "10.mp3", .title = "z", .artist = "Émile"},
    });
    // Artist without regard to ASCII case, then title, empty ones last; then
    // the music folder's path, and the file's path, by bytes. "Émile" isn't
    // ASCII, so it's compared by bytes, after "Zeta".
    const std::vector<std::string> order{"3.mp3", "2.mp3", "1.mp3", "0.mp3",  "6.mp3",
                                         "5.mp3", "9.mp3", "8.mp3", "10.mp3", "4.mp3"};
    CHECK(lib.ordered("") == order);
    CHECK(lib.ordered("mp3") == order);
    const ks::library::SearchResults found = lib.found("");
    REQUIRE(found.files.size() == 10);
    CHECK(found.files.at(5).folder == lib.folder("b").string());
    CHECK_FALSE(found.more);

    // The cap.
    const ks::library::SearchResults three = lib.found("", 3);
    CHECK(three.files.size() == 3);
    CHECK(three.more);
    CHECK(lib.ordered("", 3) == std::vector<std::string>{"3.mp3", "2.mp3", "1.mp3"});
    const ks::library::SearchResults ten = lib.found("", 10);
    CHECK(ten.files.size() == 10);
    CHECK_FALSE(ten.more);
    const ks::library::SearchResults one = lib.found("", 1);
    CHECK(one.files.size() == 1);
    CHECK(one.more);
    CHECK(lib.found("", 1000).files.size() == 10);
    CHECK(refused(lib, "", 0));
    CHECK(refused(lib, "", 1001));
    CHECK(refused(lib, "gamma", 0));

    // 200 by default.
    std::vector<Row> many;
    many.reserve(201);
    for (int i = 0; i < 201; ++i) {
        many.push_back(Row{.folder = "c", .path = std::to_string(i) + ".mp3", .title = "Many"});
    }
    lib.add(many);
    const ks::library::SearchResults capped = lib.found("many");
    CHECK(capped.files.size() == ks::library::kDefaultSearchLimit);
    CHECK(ks::library::kDefaultSearchLimit == 200);
    CHECK(ks::library::kMaxSearchLimit == 1000);
    CHECK(capped.more);
    CHECK(lib.found("many", 201).files.size() == 201);
    CHECK_FALSE(lib.found("many", 201).more);
}

TEST_CASE("Search: queries that are refused", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "q.mp3", .title = "Near Or And Not"},
        Row{.path = "w.mp3", .title = "Wholly Different"},
    });

    // Not valid UTF-8.
    CHECK(refused(lib, "\xff"));
    CHECK(refused(lib, "abc\xc3"));
    CHECK(refused(lib, "\xc0\xaf"));
    CHECK(refused(lib, "\xed\xa0\x80"));
    CHECK(refused(lib, "\xf4\x90\x80\x80"));
    CHECK(refused(lib, std::string_view{"a\0\xff", 3}));

    // Too long.
    CHECK(ks::library::kMaxSearchQuerySize == 1024);
    CHECK(refused(lib, std::string(1025, 'a')));
    CHECK_FALSE(refused(lib, std::string(1024, 'a')));
    std::string many_terms;
    while (many_terms.size() < 1024) {
        many_terms += many_terms.size() % 4 == 0 ? "n " : "o ";
    }
    REQUIRE(many_terms.size() == 1024);
    CHECK(lib.paths(many_terms) == Paths{"q.mp3"});
    std::string many_filters;
    while (many_filters.size() + 8 <= 1024) {
        many_filters += "title:n ";
    }
    CHECK(lib.paths(many_filters) == Paths{"q.mp3"});

    // Control characters, a NUL included, are text.
    CHECK(lib.paths(std::string_view{"near\0or", 7}) == Paths{"q.mp3"});
    CHECK(lib.paths("near\x01or\x7f") == Paths{"q.mp3"});

    // FTS5's own syntax is text.
    for (const std::string_view query : {"NEAR(a b)",
                                         "a OR b",
                                         "a AND NOT b",
                                         "{title}: a",
                                         "a*",
                                         "^a",
                                         "a + b",
                                         "\"",
                                         "(",
                                         ")",
                                         "*",
                                         ":",
                                         "title:",
                                         "-a",
                                         "a:b:c",
                                         "NOT",
                                         "OR",
                                         "AND",
                                         "NEAR",
                                         "{",
                                         "}",
                                         "^",
                                         "+",
                                         R"("a"*)",
                                         "title : a",
                                         R"(""")",
                                         "near/3",
                                         "NEAR(near or, 2)",
                                         "'",
                                         "`a`",
                                         "[a]",
                                         R"(a"b"c")",
                                         "*a",
                                         "a**",
                                         "rank:1",
                                         "rowid:1",
                                         "files_search:a"}) {
        CAPTURE(query);
        CHECK(lib.find(query).has_value());
    }
    // What the fuzz target checks, on a few queries.
    using ks::search::test::answer_allowed;
    using ks::search::test::valid_utf8;
    CHECK(valid_utf8("plain"));
    CHECK(valid_utf8("Beyonc\xc3\xa9 \xf0\x9f\x8e\xb5"));
    CHECK_FALSE(valid_utf8("\xc3"));
    CHECK_FALSE(valid_utf8("\xed\xa0\x80"));
    CHECK_FALSE(valid_utf8("\xe0\x80\xaf"));
    for (const std::string& query :
         {std::string{"\xff"}, std::string{"a"}, std::string{"\"("}, std::string(1025, 'x'),
          std::string{"title:\"x"}, std::string{"\0", 1}}) {
        CAPTURE(query);
        CHECK(answer_allowed(query, lib.find(query)));
    }

    CHECK(lib.paths("OR") == Paths{"q.mp3"});
    CHECK(lib.paths("AND") == Paths{"q.mp3"});
    CHECK(lib.paths("NOT") == Paths{"q.mp3"});
    CHECK(lib.paths("near or and not") == Paths{"q.mp3"});
    CHECK(lib.paths("NEAR(or and)") == Paths{"q.mp3"});
    CHECK(lib.paths("^a") == Paths{"q.mp3"});
    CHECK(lib.paths("a*") == Paths{"q.mp3"});
    CHECK(lib.paths("wholly OR near").empty());
    CHECK(lib.paths("*") == Paths{"q.mp3", "w.mp3"});
    CHECK(lib.paths("(") == Paths{"q.mp3", "w.mp3"});
    // "{title}:" is the word "title", which no file holds.
    CHECK(lib.paths("{title}: wholly").empty());
}

TEST_CASE("Search: alongside a writer", "[search]") {
    SearchLibrary lib;
    lib.add(std::vector<Row>{
        Row{.path = "committed.mp3", .title = "Shared Song"},
    });
    lib.add(Row{.path = "also.mp3", .title = "Shared Too"});

    // A writer holds the lock, with a transaction open that adds a file.
    ks::library::Database writer = lib.writer();
    SQLite::Database& connection = *writer.connection();
    connection.exec("BEGIN IMMEDIATE");
    connection.exec("INSERT INTO tracks (hash, hash_version, codec, sample_rate, channels, "
                    "frames) VALUES (randomblob(16), 2, 'mp3', 44100, 2, 1)");
    connection.exec(
        "INSERT INTO files (folder_id, path, size, mtime_ns, ctime_ns, added_at, track_id, "
        "title, artist, album, album_artist, genre, comment, composer, remixer, label, "
        "grouping, year, track_number, bpm, initial_key) SELECT id, 'uncommitted.mp3', 1, 1, 1, "
        "1, last_insert_rowid(), 'Shared Pending', '', '', '', '', '', '', '', '', '', '', '', "
        "'', '' FROM music_folders");

    // A deadline that only catches a hang.
    const fs::path library = lib.library();
    std::future<std::set<std::string>> search = std::async(std::launch::async, [&] {
        std::set<std::string> paths;
        const std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_reader(library, true, at(kT0));
        if (!db) {
            paths.insert("can't open: " + db.error().message);
            return paths;
        }
        const std::expected<ks::library::SearchResults, ks::library::SearchFailure> results =
            ks::library::search(*db, "shared");
        if (!results) {
            paths.insert("can't search: " + results.error().message);
            return paths;
        }
        for (const ks::library::File& file : results->files) {
            paths.insert(file.path);
        }
        return paths;
    });
    REQUIRE(search.wait_for(10s) == std::future_status::ready);
    CHECK(search.get() == Paths{"also.mp3", "committed.mp3"});
    connection.exec("ROLLBACK");

    // A library that doesn't exist: nothing found, nothing created.
    const TempDir dir;
    const fs::path nowhere = dir.path() / "nowhere";
    {
        const std::expected<ks::library::Database, ks::library::OpenFailure> db =
            ks::library::open_reader(nowhere, true, at(kT0));
        REQUIRE(db.has_value());
        const std::expected<ks::library::SearchResults, ks::library::SearchFailure> results =
            ks::library::search(*db, "anything");
        CAPTURE(results ? std::string{} : results.error().message);
        REQUIRE(results.has_value());
        CHECK(results->files.empty());
        CHECK_FALSE(results->more);
        const std::expected<ks::library::SearchResults, ks::library::SearchFailure> everything =
            ks::library::search(*db, "");
        REQUIRE(everything.has_value());
        CHECK(everything->files.empty());
    }
    CHECK_FALSE(fs::exists(nowhere));
}

TEST_CASE("Search: it uses the index", "[search]") {
    const SearchLibrary lib;
    constexpr std::size_t kFiles = 20'000;
    const std::vector<ks::search::test::GeneratedFile> files =
        ks::search::test::generate(1, kFiles);
    {
        ks::library::Database db = lib.writer();
        const fs::path music = lib.folder("music");
        ks::library_core::test::make_folder(music);
        REQUIRE(ks::library::add_music_folder(db, music, at(kT0)).has_value());
        REQUIRE_NOTHROW(ks::search::test::write_files(*db.connection(), 1, files,
                                                      kT0.time_since_epoch().count()));
    }

    const ks::search::test::GeneratedFile& target = files.at(1234);
    const std::string query = "path:\"" + target.path + "\"";
    const ks::library::SearchResults results = lib.found(query);
    CAPTURE(query, results.steps);
    bool has_target = false;
    for (const ks::library::File& file : results.files) {
        has_target = has_target || file.path == target.path;
    }
    CHECK(has_target);
    CHECK(results.files.size() <= 3);
    CHECK(results.steps > 0);
    CHECK(results.steps < static_cast<std::int64_t>(kFiles));
}
