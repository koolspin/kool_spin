# Search (Phase 2, step 5)

## Summary

`search()` and `ks-library search` search the library by its tags and paths. Migration 3 adds an external-content FTS5 index, `files_search`, which triggers keep in step with `files`. A query is parsed by our own code into words, quoted phrases, and field filters, tokenized with the index's own `unicode61` tokenizer, and rebuilt as a `MATCH` expression in which every token is quoted. No query text reaches FTS5 as syntax. Every term's last token is a prefix, and the terms are combined with AND. Results are present files that were read, ordered by artist and title (empty last, ASCII case ignored), then music folder and path, and capped at 200 by default and 1,000 at most. Built by the loop in passes 1 to 7 from `specs/search/spec.md` and `plan.md`.

## What was built, task by task

1. **Migration 3:** requirement 1's SQL verbatim (the FTS5 table, the `rebuild`, and three triggers); `kSchemaVersion` 3. Tests: `tests/library/search_index_test.cpp`.
2. **Parsing the query into terms:** private `src/library/query.h`/`query.cpp` (`split_terms()`, the eight filter columns), and the public `query_problem()` in `<ks/library/search.h>` (UTF-8 and the 1,024-byte limit), which `search()` and `ks-library` both call. Tests: `tests/library/query_test.cpp`.
3. **Tokens and the `MATCH` expression:** `detail::Tokenizer` (RAII over `unicode61`, found with `SELECT fts5(?1)` through the raw `sqlite3` API, because SQLiteCpp can't bind a pointer) and `detail::match_expression()` in `src/library/match.cpp`. Tests: `tests/library/match_test.cpp`.
4. **`search()`, one plan:** `src/library/search.cpp`. It fetches `limit + 1` rows so it knows whether more matched, and sums VM steps over every statement into `steps`. Row reading moved into private `src/library/rows.h`/`.cpp` (`kFileColumns`, `read_file()`, and a thin `Statement` wrapper, since `sqlite3_stmt_status()` needs the raw handle), which `list_files()` now shares. Tests: `tests/library/search_test.cpp`.
5. **`ks-library search`:** `search [--limit <n>] <words>...` in `src/apps/library/options.cpp` and `run.cpp`. It prints seven tab-separated fields through `one_line()` and reports a usage error with status 2. Tests: `tests/library_app/options_test.cpp`, `run_test.cpp`.
6. **Two plans, for speed:** migration 3 ends with `files_by_order`, edited in place. A count on the index alone picks the plan: above 3,000 matches (and for the empty query), `files AS f INDEXED BY files_by_order CROSS JOIN music_folders` walks the order index; otherwise `files AS f NOT INDEXED JOIN` drives from the matches. Private `src/library/search_plans.h`. Tests: `tests/library/search_plans_test.cpp` (the plans agree on a library full of ties, and `EXPLAIN QUERY PLAN` pins each).
7. **Finish:** the full workflows, the fuzz targets, lint, a check for macOS hazards, and this description.

## Results

- **In the loop's sandbox (pass 7), Linux:** in the `debug`, `asan`, and `rtsan` workflows (957, 956, and 958 tests), the only failures are the 158 tests that start `kool_spin`. They fail at the supervisor socket, as `CLAUDE.md` says, and are the same set that failed before this feature. Every search acceptance test passes (14, and the `[hardware]` timing test skips itself). Every earlier acceptance test that doesn't start `kool_spin` passes, "Scanner: schema version 2" included. `ks_search_query_fuzz` and `ks_library_args_fuzz` pass under `fuzz`. `tools/lint.sh` is clean.
- **Outside the sandbox, Linux (2026-12-14):** the full `debug` suite passes, 957 tests, the 158 that start `kool_spin` included; the five skips are the usual ones (health, awake, and the two `[hardware]` timing tests).
- **Hardware tier, Linux desktop** (`tools/hardware.sh linux-desktop`, `docs/hardware/linux-desktop.md`): a search over 100,000 files takes 2.3 ms at p50, 8.8 ms at p95, and 13.2 ms at the slowest, against a limit of 20 ms. The rescan of 10,000 unchanged files still passes (0.025 s, limit 2 s).
- **MacBook Air, macOS 26.6, M5** (the maintainer's run, `docs/hardware/macbook-air.md`): the `debug` suite passes; a search over 100,000 files takes 1.4 ms at p50, 5.6 ms at p95, and 7.7 ms at the slowest.
- **macOS hazards:** the new code's only `std::from_chars` parses an integer (`--limit`), with no `std::jthread` and no `std::min`/`std::max` that deduce from mixed types. CI on macOS is still the real check.

## Left for the maintainer

- `[manual]` **Real music**, on Linux and macOS: the maintainer's library, migrated to version 3 by its first search. Search for artists, titles, a word typed a letter at a time, a folder's name, a name with a diacritic typed without it, and a phrase. A search during a `scan --full` should answer at once.
- `[auto]` **Every CI configuration**, including macOS arm64.

## Done since the loop

- `[hardware]` **Under 20 ms at p95** ("Search: timing 100000 files"), through `tools/hardware.sh`: 8.8 ms on the Linux desktop (13.2 ms at the slowest) and 5.6 ms on the MacBook Air (7.7 ms at the slowest), recorded in `docs/hardware/`. The MacBook's `debug` suite passes too.
- **Documents** (requirement 24): `CLAUDE.md`'s status records step 5. ADR 0004 §7 still matches: `files_by_order` is a detail of the implementation that requirement 1 allows.

## Deviations and choices

None of these departs from the spec. Each is a reading recorded in the plan:

- **A second index, `files_by_order`,** in migration 3 (requirement 1 allows it), with each plan pinned to its index by `INDEXED BY` or `NOT INDEXED`, at the maintainer's review.
- **The plans' threshold** of 3,000 matches is a tuning value. Both plans give the same results, which the unit tests check.
- **A filter is recognised** only when its name is the whole text before the first colon, with no `"` before it. `artist:a:b` is the text `a:b` in the artist field.
- **A term with no tokens is dropped,** a filter's included. `artist:` doesn't restrict the search to files with an artist.
- **Colocated tokens are skipped** when the expression is built.
- **The tokenizer is created for each search,** not cached.
- **`BadQuery` is decided before the database is opened,** so `ks-library` reports it as a usage error without creating anything.
- **A word starting with `-`** is still an unknown option to `ks-library` (spec, open question 6; `--` is out of scope).

## Learnings worth adding to `CLAUDE.md`

- SQLiteCpp can't bind a pointer (`sqlite3_bind_pointer`) and keeps its `sqlite3_stmt` private, so `fts5_api` lookup and `sqlite3_stmt_status()` go through the raw API (`src/library/rows.h`'s `detail::Statement`).
- A query plan that a test depends on (steps counted, an index walked) should be pinned with `INDEXED BY`/`NOT INDEXED` and checked with `EXPLAIN QUERY PLAN`, since adding an index can change SQLite's choice.

## Protected paths

The loop's commits (`ebd20e6` to `c1a1568`) touch no protected file. These came interactively, at the maintainer's request, and need the `protected-paths-approved` label: the spec, its acceptance tests, the generator, the fuzz targets, ADR 0004, and the change to "Scanner: schema version 2" (`d830d12`, `004cacb`); and `CLAUDE.md`'s status (`b90f1ac`).

🤖 Generated with [Claude Code](https://claude.com/claude-code)

https://claude.ai/code/session_01SGcm8PDtnQ143bNxkqqz97
