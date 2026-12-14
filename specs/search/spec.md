# Feature: Search (step 5)

- **Status:** Approved by the maintainer on 2026-12-13. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 5 (ADR 0004 §11)
- **Built by:** loop, after this spec, its acceptance tests, and the synthetic library generator are written interactively

## Goal

Find any file in the library as fast as a DJ types. `ks-library search` takes a few words, or the start of one, and lists the files whose tags or path hold them, in artist and title order, capped so a search never returns the whole library. An FTS5 index over each file's tags and path, kept up to date by the database itself, makes a search over 100,000 files take under 20 ms at p95 on the reference machines. The query is parsed by our own code, so no text a user types can produce an FTS5 syntax error.

## Context

- **ADRs that apply:**
  - **ADR 0004 §7:** an FTS5 index over each file's title, artist, album, genre, comment, and file name, with the `unicode61` tokenizer, diacritics removed, and prefix indexes; words combined with AND; results ranked and capped; measured on a synthetic library of 100,000 tracks, made by a generator in the repo, under 20 ms at p95. The query syntax, the ranking, and the cap are this spec's to decide, and requirement 25 amends the rest.
  - **ADR 0004 §1:** read-only commands such as `search` open the database read-only, take no lock, and run during a scan. One that finds an older schema migrates it first, through the writer's lock.
  - **ADR 0004 §6:** hand-written SQL, numbered migrations, WAL with `synchronous=FULL`.
- **What exists:**
  - **The library core** (`specs/library-core/spec.md`): `open_writer()`, `open_reader()`, migrations and the backup before each one, and `ks-library`'s command line, which `search` joins.
  - **The scanner** (`specs/scanner/spec.md`): schema version 2, with `files` (a path relative to its music folder, its status, `missing_since`, a track or a refusal, and 14 tags) and `tracks`. `ks::library::File` and `list_files()` in `<ks/library/files.h>`. Every write to `files` is the scanner's (new, changed, moved, refused, missing, back again) or `folder remove`'s (`ON DELETE CASCADE`).
  - **SQLite 3.54.1 with FTS5,** which the step 1 smoke test (`tests/deps/sqlite_test.cpp`) checks is built in.
- **What the prototype measured** (2026-12-13, the Linux desktop, Python's SQLite 3.45 over 100,000 synthetic rows, with queries typed one letter at a time):
  - **bm25 relevance**, FTS5's `ORDER BY rank`, took 72–98 ms at p95: it scores every match before the cap applies, and a first letter matches half the library. That rules it out.
  - **Artist and title order, with a one-letter prefix index:** about 14 ms at p95. Unordered: about 3 ms. The one-letter prefix index adds about 15% to the database (41 MB to 47 MB).
  - **A term with no letters or digits empties the result:** FTS5 matches `"&"*` against nothing, so `"drum"* "&"* "bass"*` finds no files. Requirement 6 drops such terms.
  - **A cascaded delete fires `files`' delete triggers,** so triggers keep the index right when a music folder is removed.
  - **An external-content index's `integrity-check`** compares the index with `files`, and catches a row changed behind its back.
- **What the reference implementation measured** (2026-12-13, the Linux desktop, `release`, the timing criterion's test, against the generator of requirement 19): the acceptance tests were checked against a throwaway implementation of this spec, which was then discarded, so that the build loop writes its own. All of them passed. Its timings, at p95 over the query set of requirement 20:
  - **The obvious query,** FTS5's match joined to `files`, sorted in requirement 10's order, and limited: 21–24 ms. Fetching only the IDs in the sort, and the 200 rows after it, gave 21 ms. A query whose first letter matches 60,000 files sorts all of them to keep 200.
  - **Two plans, chosen by the match count:** an expression index on `files (artist = '', artist COLLATE NOCASE, title = '', title COLLATE NOCASE)`, walked in order, keeping the files in the match set (`f.id IN (SELECT rowid FROM files_search WHERE files_search MATCH ?)`), for a query that matches more than 3,000 files (counted first, with `count(*)` on the index alone); and the match joined and sorted, for one that matches fewer: 8.6 ms, and 13.7 ms at the slowest. That's one way to meet the criterion, not a requirement.
- **The maintainer's design choices** (2026-12-13):
  - results are in artist and title order, not ranked by relevance (requirement 10);
  - the syntax is words, quoted phrases, and field filters (`artist:daft`), with no exclusion;
  - the index also covers remixer and label, which DJs search by, and which the scanner already stores;
  - the index covers each file's path relative to its music folder, not only its name, so that the folders DJs sort music into are searchable (`Deep House/2019`). That amends ADR 0004 §7;
  - a search returns only files that are present and were read: those a deck can load.
- **This changes the scanner's acceptance tests:** "Scanner: schema version 2" checks that `kSchemaVersion` is 2, and that a version 1 library is migrated to 2. With schema version 3, it checks that a new library is at `kSchemaVersion`, and has version 2's tables, and that a version 1 library is migrated to `kSchemaVersion`. That change is made with this spec's acceptance tests, interactively, since they're protected; what they check of version 2 doesn't change.
- **The API exists before the code:** the acceptance tests compile against `<ks/library/search.h>`, whose bodies are stubs until the loop builds them, so every acceptance test fails until then.
- **The generator is written interactively,** with the acceptance tests, and protected: it decides what the 20 ms criterion is measured against, and a loop can't change that, just as ADR 0004 §9 protects the BPM evaluation's synthetic set. ADR 0004 §11 had the loop build it (requirement 25).
- **Terms:**
  - a *searchable file* is a row of `files` that is present (`missing_since` empty) and was read (it has a track);
  - a *term* is a piece of the query that one or more words make up (requirement 4);
  - a *token* is what the index's tokenizer makes of text: a run of letters and digits, folded to lower case, without diacritics.

## Requirements

### Schema version 3

1. **`kSchemaVersion` is 3.** Migration 3 adds:

    ```sql
    CREATE VIRTUAL TABLE files_search USING fts5 (
        title, artist, album, genre, comment, remixer, label, path,
        content = 'files',
        content_rowid = 'id',
        tokenize = 'unicode61 remove_diacritics 2',
        prefix = '1 2 3'
    );

    INSERT INTO files_search (files_search) VALUES ('rebuild');

    CREATE TRIGGER files_search_insert AFTER INSERT ON files BEGIN
        INSERT INTO files_search (rowid, title, artist, album, genre, comment, remixer, label, path)
        VALUES (new.id, new.title, new.artist, new.album, new.genre, new.comment, new.remixer, new.label, new.path);
    END;

    CREATE TRIGGER files_search_delete AFTER DELETE ON files BEGIN
        INSERT INTO files_search (files_search, rowid, title, artist, album, genre, comment, remixer, label, path)
        VALUES ('delete', old.id, old.title, old.artist, old.album, old.genre, old.comment, old.remixer, old.label, old.path);
    END;

    CREATE TRIGGER files_search_update
    AFTER UPDATE OF title, artist, album, genre, comment, remixer, label, path ON files BEGIN
        INSERT INTO files_search (files_search, rowid, title, artist, album, genre, comment, remixer, label, path)
        VALUES ('delete', old.id, old.title, old.artist, old.album, old.genre, old.comment, old.remixer, old.label, old.path);
        INSERT INTO files_search (rowid, title, artist, album, genre, comment, remixer, label, path)
        VALUES (new.id, new.title, new.artist, new.album, new.genre, new.comment, new.remixer, new.label, new.path);
    END;
    ```

    Migration 3 may also add indexes on `files` that searches need, such as one in requirement 10's order (see **What the reference implementation measured**); nothing else.

    Version 2 databases are migrated as `specs/library-core/spec.md` says, backed up first, and their files are indexed by the `rebuild`. A version 1 database gets migrations 2 and 3.
2. **The index holds every file,** present, missing, or refused, and is changed only by the triggers, so it always agrees with `files`: FTS5's `integrity-check` with `rank` 1 passes after any change to `files`. No code writes to `files_search` but migration 3. Which files a search returns is decided when it reads (requirement 9).

### The query

3. **The query** is text: valid UTF-8, of at most 1,024 bytes (`kMaxSearchQuerySize`). Any other query is refused (`SearchError::BadQuery`), with a message that says why. A query may hold any other character, control characters included.
4. **Terms:** the query is split into terms at ASCII whitespace (space, tab, newline, vertical tab, form feed, carriage return) that isn't inside double quotes:
    - a `"` opens a quotation, and the next `"` closes it; one left open runs to the end of the query, so a half-typed phrase still searches;
    - the quotes aren't part of the term's text, and a term may mix quoted and unquoted parts (`"one more"time` is the text `one moretime`);
    - so `daft "one more time" ac/dc` is three terms: `daft`, `one more time`, and `ac/dc`.
5. **Field filters:** a term that starts, before any `"`, with `title:`, `artist:`, `album:`, `genre:`, `comment:`, `remixer:`, `label:`, or `path:`, in any ASCII case, matches only in that field; its text is what follows the colon (`artist:"daft punk"` has the text `daft punk`). `path` is the path relative to its music folder. Any other text before a colon is part of the term's text (`12:30`, `bpm:128`).
6. **Tokens:** each term's text is split into tokens by the index's own tokenizer, through FTS5's tokenizer API (`fts5_api::xFindTokenizer`), exactly as the index splits what it stores. So case and diacritics don't matter (`BEYONCÉ` finds `Beyonce`), and punctuation separates words (`ac/dc` is the tokens `ac` and `dc`). A term with no tokens (`&`, `-`, `"`, `artist:`) is dropped: it neither matches nor excludes anything.
7. **Matching:** a term matches a file when its tokens appear in that order, next to each other, in one of the file's indexed fields, or in its field if it has a filter; its last token matches any token that starts with it (`one mor` matches `One More Time`), and its other tokens match whole tokens. A file matches the query when it matches every term, in any order. A query with no terms left matches every file.
8. **Never FTS5's syntax:** the query's text never reaches FTS5 as query syntax. The `MATCH` expression is built from the tokens alone, each quoted, so no query can make FTS5 report a syntax error: a query is refused only for requirement 3's reasons, and a search fails otherwise only for a database error.

### Results

9. **Which files:** a search returns only searchable files: present, and read. A missing file, and a refused one, are never returned, even when they match.
10. **Order:** the matching files are sorted by:
    1. artist, with files whose artist is empty after the rest;
    2. title, likewise;
    3. their music folder's path, by bytes;
    4. their own path, by bytes.

    Artists and titles are compared as SQLite's `NOCASE` compares them: ASCII letters without regard to case, and everything else by bytes.
11. **The cap:** a search returns at most `limit` files, from 1 to 1,000 (`kMaxSearchLimit`), and 200 by default (`kDefaultSearchLimit`): the first, in requirement 10's order. A `limit` outside that range is refused (`BadQuery`). The result says whether more files matched than it holds.
12. **Counted work:** the result reports how many steps SQLite's virtual machine took for the search (`sqlite3_stmt_status()` with `SQLITE_STMTSTATUS_VM_STEP`, summed over every statement the search ran), so that tests can check, without timing it, that a search uses the index rather than reading every file (`docs/process.md`, "Timing: CI and the hardware tier").
13. **A reader:** a search opens the library with `open_reader()`: it takes no lock, runs while a writer holds it, and sees what the writer last committed. A library that doesn't exist yet is empty, and a search of it returns nothing and creates nothing. An older library is migrated first, as `specs/library-core/spec.md` requirement 9 says.

### `ks-library search`

14. **`ks-library [--library-dir <path>] search [--limit <n>] [<word>...]`** is a reader. Its words, joined with one space each, are the query: `ks-library search daft 'artist:"daft punk"'` searches for `daft artist:"daft punk"`. With no words, it lists every searchable file, up to the limit. `--limit` takes a decimal number from 1 to 1,000. Usage errors (status 2, as `specs/library-core/spec.md` requirement 26 says): `--limit` twice, or without a number in range, or with any command but `search`; `--long`, `--full`, or `--runtime-dir` with `search`; a query that requirement 3 refuses. `--help` shows the new command.
15. **Output:**
    - **Standard output:** one line for each file found, in order, with seven fields separated by tabs: artist, title, album, genre, the `bpm` tag, the `initial_key` tag, and the file's full path (its music folder's path, `/`, and its path). Control characters in any field, tabs and newlines included, are printed as `\xNN`, so that each file is one line with seven fields. Nothing else.
    - **Standard error,** when more files matched than the limit: `ks-library: more than <n> files match; showing the first <n>`. Errors as `specs/library-core/spec.md` requirement 25 says.
16. **Exit status:** 0 when the search ran, whether or not it found anything; 1 when the library can't be opened or read (`specs/library-core/spec.md`); 2 for a usage error.

### The API

17. **`<ks/library/search.h>`** holds, at least:
    - `kMaxSearchQuerySize` (1,024), `kDefaultSearchLimit` (200), and `kMaxSearchLimit` (1,000);
    - **`search(database, query, limit)`**, which returns the files found, as `ks::library::File`s (`<ks/library/files.h>`) with every column, in order; whether more matched; and the steps of requirement 12; or a `SearchFailure`: `SearchError::BadQuery` or `SearchError::Database`, with a one-line message without a prefix.

    The acceptance tests fix the header's name and the declarations they use; the build may add to it.
18. **Errors are values,** as in `specs/library-core/spec.md` requirement 29. **`ks::library` still links nothing new:** FTS5's tokenizer API is part of SQLite.

### The synthetic library

19. **The generator,** in `tests/acceptance/search/`, protected, written with the acceptance tests:
    - **Deterministic:** the same seed and count give the same rows, byte for byte, on Linux and macOS. It uses its own pseudo-random generator (SplitMix64) and integer weights, and no floating point, so that no library function can make it differ between platforms.
    - **Shaped like a DJ's library, and harder:** about 6,000 words made of syllables, some with diacritics, chosen with Zipf-like frequencies, so that a few words appear in most files, as `the`, `mix`, and `remix` do in real ones, and a first letter matches a large share of the library; 9,000 artists, of one to three words, also Zipf-like; titles of one to four words, with a remix in about a third; albums, 50 genres, remixers and labels from their own Zipf-like lists, comments in about half the files, and the other tags; and a path of `<genre>/<artist>/<album>/<nn> - <artist> - <title>.<extension>`.
    - **Every file searchable,** in one music folder, each with a track of its own.
    - **A helper program,** `ks_search_generator <library-dir> <music-folder> <count> [<seed>]`, writes such a library through `ks::library`, in one transaction, so that the maintainer can try `ks-library search` on it.
20. **The query set:** the generator also gives the queries that the timing criterion runs: for 200 files it chooses, the first word of the artist or the title typed one letter at a time, each prefix a query; for a name of two words or more, the first word and then each prefix of the second; and the same with an `artist:` or `title:` filter for some. That's what a DJ's typing sends a search box, each letter a search, and the short prefixes are the slow ones.

### Fuzzing

21. **`ks_search_query_fuzz`**, a new fuzz target in `tests/acceptance/search/`, runs `search()` with each input as the query against a small library: it never crashes, and never fails with `SearchError::Database`; a query is refused only when requirement 3 says. It runs clean under the `fuzz` preset. **`ks_library_args_fuzz`** reaches `search` and `--limit`.

### Everything still holds

22. **Writers aren't slowed in a way that matters:** the triggers add the index's work to each write of `files`. The scanner's rescan of unchanged files writes nothing, so its timing criterion is unaffected.
23. **Killed at any moment:** the index changes in the same transaction as the files it indexes, so a writer killed at any moment leaves them in agreement (`specs/library-core/spec.md` requirement 30).

### The documents

24. **Done interactively,** since a loop can't edit protected files: ADR 0004, with this spec, as requirement 25 says; and `CLAUDE.md`'s status, which records step 5, once it's built.
25. **ADR 0004** changes with this step:
    - **§7, the index:** the indexed fields are the title, artist, album, genre, comment, remixer, label, and the path relative to the music folder, not only the file name; prefix indexes of one, two, and three characters; an external-content FTS5 table that triggers keep in step with `files`.
    - **§7, the results:** ordered by artist and title, not ranked by relevance, which the prototype measured at 72–98 ms at p95; capped at 200 by default, and 1,000 at most; only present files that were read. The syntax: words, quoted phrases, and field filters, every word's last token a prefix, all combined with AND, and parsed by our own code through the index's tokenizer.
    - **§11, step 5:** the generator is written interactively, with the acceptance tests, and protected.

## Acceptance criteria

The tests are in `tests/acceptance/search/`. Each uses a library folder of its own, in a temporary directory, never the user's. Most write a library's rows directly, through SQL, as the scanner would; one scans with the scanner's fake reader (`tests/acceptance/scanner/fake_reader.h`). None starts `kool_spin`, so they all run in the build loop's sandbox.

**Timing:** following `docs/process.md`'s two tiers, the `[auto]` tests count what a search does (the virtual machine's steps), and their deadlines only catch a hang. How long a search takes is a `[hardware]` criterion, measured on the reference machines.

The schema (`schema_test.cpp`):

- [ ] `[auto]` **Version 3:** a new library is at version 3, with `files_search` and its three triggers, as requirement 1 says. A version 2 library with files, written by migrations 1 and 2, is migrated, after a backup: its files are found by searching, and `integrity-check` passes. A version 1 library is migrated to version 3. (test: "Search: schema version 3")
- [ ] `[auto]` **The index follows the files:** after files are added, retagged, moved to a new path, marked missing, back again, refused, and removed with their music folder, by scans with the fake reader, `integrity-check` passes after each, and a search finds each file by its new tags and path, and no longer by its old ones. (test: "Search: the index follows the files")

The query and its results (`search_test.cpp`), on small libraries whose rows the tests write:

- [ ] `[auto]` **Words:** a word finds the files that hold it in any indexed field, the path's folders included; the start of a word finds it, from one letter; two words find only the files that hold both, in any order and any fields; case and diacritics don't matter, both ways (`beyonce`, `BEYONCÉ`); a word no file holds finds nothing. (test: "Search: words")
- [ ] `[auto]` **Phrases:** `"one more time"` finds `One More Time` and not `Time for One More`; a phrase's last word may be a prefix (`"one more ti`), with its quote left open; `ac/dc` finds `AC/DC` and not `DC AC`; `"one more"time` is one term. (test: "Search: phrases")
- [ ] `[auto]` **Field filters:** each of the eight filters matches its field and not the others; `ARTIST:` works as `artist:`; `artist:"daft punk"` is a phrase in the artist field; `path:house` finds files in a `Deep House` folder; `12:30` and `bpm:128` are searched as text. (test: "Search: field filters")
- [ ] `[auto]` **Terms with no tokens:** `drum & bass` finds `Drum & Bass`; `&`, `-`, `"`, `artist:`, and the empty query each find every searchable file. (test: "Search: terms with no tokens")
- [ ] `[auto]` **Which files:** a missing file, and a refused one, that match aren't returned; once the missing one is back, it is. (test: "Search: only searchable files")
- [ ] `[auto]` **Order and cap:** results follow requirement 10, with artists that differ only in ASCII case, an empty artist, equal artists and titles in two music folders, and equal ones at two paths in one; a limit of 3 returns the first 3, and says more matched; a limit equal to the number of matches says none did; limits of 0 and 1,001 are refused with `BadQuery`, and 1 and 1,000 aren't. (test: "Search: order and cap")
- [ ] `[auto]` **Refused queries:** a query that isn't valid UTF-8, and one of 1,025 bytes, are refused with `BadQuery`; one of exactly 1,024 bytes isn't. A query of FTS5's own syntax (`NEAR(a b)`, `a OR b`, `a AND NOT b`, `{title}: a`, `a*`, `^a`, `a + b`, `"`, `(`, `*`, `:`) runs without an error, and finds the files whose text holds those words. (test: "Search: queries that are refused")
- [ ] `[auto]` **A reader:** while a writer holds the lock, with a transaction open that adds a file, a search runs, returns the files committed before, and not the new one, within a 10 s deadline that only catches a hang. A search of a library folder that doesn't exist returns nothing, and creates no folder. (test: "Search: alongside a writer")
- [ ] `[auto]` **It uses the index:** in a generated library of 20,000 files, a search for one file's whole path, as a `path:` phrase, finds it, and takes fewer virtual-machine steps than there are files. (test: "Search: it uses the index")

The synthetic library (`generator_test.cpp`):

- [ ] `[auto]` **Deterministic:** two libraries of 2,000 files from the same seed hold the same rows; another seed gives other rows; the first 5 files of seed 1 are those the test lists, on Linux and macOS alike. Every file is searchable, and the query set has at least 1,000 queries. (test: "Search: the generator")

The timing (`timing_test.cpp`):

- [ ] `[hardware]` **Under 20 ms at p95:** with a generated library of 100,000 files, in a `release` build, after one untimed pass over the query set (requirement 20), each query's `search()` with the default limit, timed once, takes under 20 ms at the 95th percentile, on the Linux desktop and the MacBook. The test reports p50, p95, and the slowest. (test: "Search: timing 100000 files", with no comma, which Catch2 would read as "or")

`ks-library search` (`cli_test.cpp`):

- [ ] `[auto]` **Output:** a library with files that match prints their seven fields, tab-separated, in order, with a tab and a newline in a tag printed as `\x09` and `\x0A`, as `ks-library scan` prints them; status 0. A search that finds nothing prints nothing, with status 0. More matches than `--limit 2` print 2 lines, and the line on standard error. (test: "ks-library search: output")
- [ ] `[auto]` **Usage:** each of these exits with status 2, a line starting `ks-library: `, nothing on standard output, and no library folder created: `search --limit 0`, `--limit 1001`, `--limit x`, `--limit` with no number, `--limit 2 --limit 3`, `folder list --limit 2`, `search --long`, `search --full`, `--runtime-dir` with `search`, and a query of 1,025 bytes. `--help` mentions `search`. (test: "ks-library search: usage")
- [ ] `[auto]` **Fuzzed:** `ks_search_query_fuzz` and `ks_library_args_fuzz` run clean under the `fuzz` preset. (fuzz targets: `ks_search_query_fuzz`, `ks_library_args_fuzz`)

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged, except "Scanner: schema version 2", which counts from `kSchemaVersion` (see **Context**).
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [ ] `[manual]` **Real music,** on Linux and macOS: the maintainer's library, migrated to version 3 by its first search, finds what the maintainer searches for: artists, titles, a word typed a letter at a time, a folder's name, a name with a diacritic typed without it, and a phrase; and a search during a `scan --full` answers at once.

## Out of scope

- **Excluding words** (`-remix`), and with it `--` to end the options so that a word can start with `-`; `OR`; and numeric filters (`bpm:120-128`): numeric ones need analysis (step 6) and a UI to be worth it.
- **Relevance ranking,** and highlighting what matched: the UI may add them in Phase 3, on top of this index.
- **More fields:** album artist, composer, grouping, and the rest of the tags aren't indexed.
- **Folding beyond `unicode61`:** `ß` doesn't match `ss`, `ﬁ` doesn't match `fi`, and `hiphop` doesn't match `hip-hop`.
- **Sorting by anything but requirement 10's order,** and paging past the cap: the UI's, in Phase 3.
- **Listing missing or refused files:** a later command.
- **Searching crates and playlists,** which don't exist yet.

## Open questions

None. The maintainer decided these on 2026-12-13:

1. **More fields** (requirement 1): remixer and label are indexed, with `remixer:` and `label:` filters, beyond ADR 0004 §7's list.
2. **The cap** (requirement 11): 200 by default and 1,000 at most. A results list shows a few dozen rows, and typing narrows it faster than scrolling.
3. **The query's limit** (requirement 3): 1,024 bytes, which bounds a search's work, and is still far more than anyone types.
4. **Empty artists last** (requirement 10): untagged files would otherwise come first in every search.
5. **The output's fields** (requirement 15): artist, title, album, genre, BPM, key, and path, with the path last, so that `cut -f7` gives paths for `ks-play load`.
6. **No `--`:** the tokenizer drops a leading `-`, so `-mix` would find what `mix` finds, and a path that starts with `-` can be given as `./-name`. It comes with excluding words, if they come.
7. **The generator is written interactively and protected** (**Context**), rather than by the loop as ADR 0004 §11 has it.
