# Storing the analysis (Phase 2, step 6b)

## Summary

`ks-library analyze` analyzes the library and keeps what's found. It picks the tracks that need analyzing: those never analyzed, those analyzed by other analyzer versions, and those whose cache file is missing or doesn't match. It asks `kool_spin`'s workers to analyze one file of each track. It stores the grid as found, the loudness, and the versions in a new `analyses` table (schema version 4). The beats and the 3-band waveform go in one cache file per track (`<cache>/analysis/<hh>/<hash>-<hash_version>.ksan`), outside the database, written atomically. A refused track is flagged and isn't asked for again until a version changes or `--all` is given. Like the scan, a run carries on past failures, retries `Unavailable` answers twice, commits in batches of 500 tracks or every 2 s, and is safe to kill. It connects to `kool_spin` only when there is something to ask for. The loop built it in passes 1 to 11 from `specs/analysis-storage/spec.md` and `plan.md`.

## What was built, task by task

1. **Schema version 4 and `list_analyses()`:** migration 4 is requirement 1's `CREATE TABLE analyses`, verbatim. `kSchemaVersion` is 4. `list_analyses()` (`src/library/analyses.cpp`) returns every row. `tests/library/search_index_test.cpp` now counts from `kSchemaVersion`. Tests: `tests/library/analyses_test.cpp`.
2. **The cache folder:** `cache_directory_path()`, `default_cache_directory_path()`, and `prepare_cache_folder()` in `src/library/analysis_cache.cpp`. The folder gets the state folder's checks through `ipc::open_state_directory()`, with messages naming `--cache-dir`. Tests: `tests/library/analysis_cache_test.cpp`.
3. **Writing a cache file:** `header_of()`, `cache_file_path()`, and `write_cache_file()`. The writer creates its folders through descriptors (`mkdirat`) and writes `<name>.tmp` with `O_NOFOLLOW`. It `fchmod()`s that file to 0600, `fsync()`s it, and renames it over the old file. It doesn't sync the folder (requirement 8).
4. **Checking and reading one:** `check_cache_file()` and `read_cache_file()` share `open_checked()`. It reads the 72-byte header once with `pread()`, checks every field, and checks the size with overflow-safe arithmetic before reading anything by a count. Reading also checks that the beats increase strictly and stay below `frames`.
5. **The command line:** `analyze [--all] [<folder>...]` and `--cache-dir` in `src/apps/library/options.cpp`, and `--runtime-dir` allowed with `analyze`. Tests: `tests/library_app/options_test.cpp`.
6. **Which tracks need analyzing:** `detail::plan_analysis()` (private `src/library/analyze_plan.{h,cpp}`) answers with one query joining tracks and analyses. It finds the covered and offline folders, each track's candidates in order, and whether the track needs analyzing. It opens no music file. Tests: `tests/library/analyze_plan_test.cpp`.
7. **Choosing the file:** `detail::choose_file()` opens candidates in order and keeps the first regular file whose `fstat()` matches its row. It answers `Changed` or `Unavailable` with the last candidate's reason if none qualifies.
8. **`analyze()`, asking and storing:** `src/library/analyze.cpp`. A `Writer` starts each batch lazily with `BEGIN IMMEDIATE` and runs one `INSERT OR REPLACE`. A `Run` keeps at most `kMaxClientLibraryJobs` requests waiting. It writes the cache file before the row it backs and checks each answer's hash and versions. `connect` is called only once a file has been chosen to ask for. Tests: `tests/library/analyze_test.cpp`.
9. **Retries, stopping, and losing the analyst:** an `Unavailable` track is asked again after 1 s and then 5 s, and each retry reopens the file through `choose_file()`. `NotSupported` stops the run. A lost or silent analyst makes the tracks still waiting unavailable, and what was answered is committed. The progress line comes every 10 s. Tests: `TrackedAnalyst` in `tests/library/analyze_test.cpp`.
10. **Wiring `ks-library analyze`:** private `src/apps/library/analyze.{h,cpp}`. `SessionAnalyst` wraps `client::Session` with `ks-library read`'s silence rule and turns a segment that `read_analysis()` refuses into `Error` `Refused` (`invalid analysis: <why>`). `run.cpp` prepares the cache folder before opening the library as a writer. Tests: `tests/library_app/run_test.cpp`.
11. **Finish:** the full workflows, lint, the `fuzz` preset, a check for macOS hazards, and this description.

## Results

- **In the loop's sandbox (pass 11), Linux:** I ran the full `debug`, `asan`, and `rtsan` workflows (1,042, 1,041, and 1,043 tests). Each failed the same 168 tests, all of which start `kool_spin` and fail on the supervisor socket in the sandbox (`CLAUDE.md`). That is the count pass 10 saw. Every test in `ks_analysis_storage_acceptance_tests` passes, and the `[hardware]` timing test skips itself. "ks-library analyze: usage", "Search: schema version 3", and every earlier acceptance test that doesn't start `kool_spin` also pass. `asan` reported no sanitizer errors. `rtsan`'s only reports are the expected ones from the `ks_rtsan_canary` guardrail. `tools/lint.sh` is clean.
- **Fuzzing (pass 11, `cmake --workflow --preset fuzz`):** `ks_analysis_cache_fuzz` ran 1,000,000 inputs clean in 299 s, and `ks_library_args_fuzz`, with its `analyze` seed, ran 1,000,000 clean in 156 s. The preset fails the same 168 `kool_spin` tests as the others and nothing else. The cache target's checks also run in every preset ("Analysis storage: the fuzz target's checks").
- **macOS hazards:** the new code has no `std::from_chars`, `std::strtod`, or `std::jthread`. Its three `std::min` calls compare `std::chrono` durations of one type. File status is compared through the scanner's existing helpers, not `st_mtim` directly. macOS CI is still the real check.

## Checked by the maintainer

- **The tests that start `kool_spin`**, outside the sandbox, in `debug`: all four `ks-library analyze` tests ("real files", "a worker crash flags its track", "an invalid result", "without kool_spin") and the `ks-library analyze-file` tests pass, along with the rest of this step's tests and 6a's.
- **Linux `tsan`:** the full workflow passes.
- **macOS:** builds and passes on the MacBook.
- `[hardware]` **A run with nothing to do takes seconds:** 0.110 s on the Linux desktop and 0.127 s on the MacBook, against 2 s (`docs/hardware/`). Every other `[hardware]` test passed on both machines too; search p95 is unchanged by schema version 4 (8.1 ms and 5.6 ms).
- `[manual]` **Real music**, on Linux and macOS: passed.
- `[manual]` **While playing**, on the Inpulse 500: passed.

Still to come: CI on every configuration (`[auto]` **Every CI configuration**).

## After the loop

- **The "changed" line names the file that changed** (`effd74c`): when none of a track's files could be used, the line named the last file tried, which might only have been unreadable. Found at review.
- **`CLAUDE.md`'s status** records step 6b (`effd74c`), at the maintainer's request (requirement 33).
- **`tools/ci-flakes.sh` makes its cache folders private** (`a51d7ed`). It shares `kool_spin/` in the cache folder with `ks-library analyze`, and under a umask of 002 made it 775, which `analyze` refuses (requirement 5), as the manual check found. A folder made before this needs `chmod 700` once.
- **The hardware results** (`b4dd4d8`, `d9b479e`), and the `[hardware]` and `[manual]` criteria ticked in the spec.

## Deviations and choices

None of these departs from the spec. Each is recorded in the plan:

- **The cache file's zero field (offset 68) must be 0, a rate must be at least 100, and `points` must equal `ipc::waveform_points(frames, rate / 100)`.** The checks refuse anything else. Requirement 9 doesn't list these fields, but the fuzz target's checks need an accepted file to re-serialize to its own bytes exactly. This is the conservative reading.
- **`on_commit` gets each batch's own count,** not a running total, as `scan()` does. This was settled at the plan's review.
- **`connect` is called when the first file has been chosen,** not merely when a track needs analyzing. A run whose tracks are all changed or unavailable never connects.
- **The progress line's `<n>`** counts tracks answered among those that need analyzing (analyzed, refused, unavailable, and changed).
- **Under `--all`, or when versions differ,** the cache file isn't checked, since the track is asked for anyway.
- **The writer `fchmod()`s the `.tmp` file to 0600:** a stale one left by a killed run keeps its old mode through `O_TRUNC`.

## Learnings from the loop

Not added to `CLAUDE.md`: the first is the codebase's convention already, and the others are about working in the sandbox.

- `open()`/`openat()` are variadic, so clang-tidy (`cppcoreguidelines-pro-type-vararg`) rejects them without the codebase's `NOLINTNEXTLINE(...): open() is variadic` reason, as in `walk.cpp`.
- In the sandbox, `tools/lint.sh` takes about 7 minutes. Filter its output with `grep -E "^/.*(warning|error):|^lint:"` to see its diagnostics.
- In the sandbox, a full acceptance run takes long, because each `kool_spin` test waits out its timeout. While iterating, run one feature's tests with `-R`.

## Protected paths

The loop's commits (`bc3e9e5` to `5a202b7`) touch no protected file. These need the `protected-paths-approved` label, and were made interactively at the maintainer's request: the spec and ADR 0004's amendments (`f287479`, `056198d`); the acceptance tests and fuzz target, the change to "Search: schema version 3", and `ks_library_args_fuzz`'s `analyze` seed (`3c5c4d3`); `CLAUDE.md`'s status (`effd74c`); and the spec's ticked criteria.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
