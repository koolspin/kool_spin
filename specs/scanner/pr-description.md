# Scanner (Phase 2, step 4)

## Summary

`ks-library scan` fills the library. It walks the music folders and skips each file whose status (its size, its modification time, and its status-change time, in nanoseconds) hasn't changed, without opening it. It asks the supervisor's workers to read the rest, and stores a row in `files` for each path and a row in `tracks` for each audio hash. A moved file keeps its row. A file that has gone is marked missing. A refused file is flagged, and an unavailable one is retried twice and then left for the next scan. An offline folder is left as it was. The scan connects to `kool_spin` only when a file needs reading. Built by the loop in passes 1 to 9 from `specs/scanner/spec.md` and `plan.md`.

## What was built, task by task

1. **Schema version 2 and the listing:** migration 2 exactly as requirement 1 gives it, `kSchemaVersion = 2`, `MusicFolder::scanned_at`, and `list_files()` (`src/library/files.cpp`). Tests: `tests/library/files_test.cpp`.
2. **The walk:** private `src/library/walk.h`/`walk.cpp` (`detail::walk_folder()`). It is iterative, through `openat(O_DIRECTORY | O_NOFOLLOW)`, `fdopendir`, and `fstatat` on the parent's descriptor, so deep paths work on macOS too. Only the music folder itself is opened by full path. Skipped names (requirement 7) are decided before any `stat`. Tests: `tests/library/walk_test.cpp`.
3. **`scan()` without reading:** `src/library/scan.cpp`, a private `Scanner` that walks, reports, classifies (one query for each folder's rows, merged with the walk's sorted files), writes the walk's transaction, and sets `scanned_at`. Offline detection, `NotFound`, `ReadOnly`, and `describe()`. `printable()` and `folder_candidates()` moved into private `src/library/lookup.h`, and `remove_music_folder()` uses them. Tests: `tests/library/scan_test.cpp`.
4. **Reading:** private `src/library/reading.h`/`reading.cpp`. It opens and `fstat()`s each file, keeps up to 16 reads waiting, writes `FileRead` and `Refused` answers, and commits batches of 500 files or every 2 s. It also handles a lost reader and a failed `connect`. Tests: `tests/library/reading_test.cpp`.
5. **Moves:** a `FileRead` for a path with no row takes a missing row of its track: one with the same file name first, then the one missing longest, then the lowest `id`. A move within one folder isn't counted `missing` there.
6. **Unavailable, `NotSupported`, and progress:** retries come from a queue ordered by due time. With nothing waiting it sleeps instead of calling `next_read()`. `NotSupported` stops all asking, and `read <n> of <m> files` is printed every 10 s.
7. **The command line:** `scan [--full] [<folder>...]` in `src/apps/library/options.cpp`, with `--runtime-dir` allowed with `read` and `scan`. `ks_library_args_fuzz` built under `fuzz` in the sandbox and passed its million runs.
8. **`ks-library scan`, run:** `SessionReader` (`src/apps/library/scan.cpp`) wraps a `client::Session`. The quiet/pong rule moved into private `src/apps/library/answering.h`/`.cpp`, which `read` and `scan` now share. `run()` opens the writer, scans with the real limits (1 s, 5 s, 500 files, 2 s, 10 s), and prints each folder's line. Tests: "ks-library run: scan" in `tests/library_app/run_test.cpp`.
9. **Handoff:** the full workflows, lint, and this description.

## After the loop: the maintainer's review

Three fixes, each with a test that fails without it:

- **A link named as music that leads nowhere is ignored** (`7445adf`). A link that pointed to itself, made a loop with another, or went through a file gave `can't list: Too many levels of symbolic links`, so `ks-library scan` exited with status 1 on every run. `ELOOP` and `ENOTDIR` from a link's `fstatat` now count as a dangling link (requirement 6). Test: "walk: links named as music that lead nowhere are ignored".
- **TSan and SQLite's WAL index header** (`f79fc16`). Under Linux `tsan`, "Scanner: written in batches" failed 5 runs in 6 on SQLite's `walIndexWriteHdr` against `walIndexTryHdr`. That header is read without a lock by design, and SQLite treats TSan's reports of it as false positives. `src/library/tsan_suppressions.cpp` suppresses those two functions only, and only in `tsan` builds; the test then passed 10 runs in 10.
- **The path limit** (`157fa6f`, the maintainer's change to the approved spec). A full path is skipped when it is longer than the system can open in one call: `PATH_MAX` less one, because `PATH_MAX` counts the terminating NUL. That is 4,095 bytes on Linux (it was `kMaxPathSize`, 4,096, which Linux can't open) and 1,023 on macOS. Requirement 7, its criterion, and ADR 0004 §5 say so. "Scanner: names that are skipped" now stores a file whose path is exactly the limit and skips one a byte longer.

## Results

- **Outside the sandbox, Linux, at `611cbc8`:** the `debug`, `asan`, and `rtsan` workflows pass (915, 914, and 916 tests), including every scanner acceptance test and the three that start `kool_spin`. `tools/lint.sh` is clean. Under `tsan`, the library and scanner tests pass (114); CI runs the rest. In the first `rtsan` run, "Library jobs: the caps" (unchanged here) failed once, in 0.69 s, at `supervisor_test.cpp:306`, with no answer for the late client's read; it then passed 30 runs alone and the whole `rtsan` suite again, and hasn't failed in CI's last 60 runs. Worth watching.
- **macOS (MacBook Air, M5):** the maintainer's `debug` workflow passes every test, including the 1,023-byte limit in "Scanner: names that are skipped".
- **`[hardware]`:** a rescan of 10,000 unchanged files took 0.029 s on the Linux desktop and 0.025 s on the MacBook Air, against 2 s (`docs/hardware/linux-desktop.md`, `docs/hardware/macbook-air.md`).
- **`[manual]`:** all three passed on 2026-12-13, as the spec records: real music (3,079 files) on Linux and macOS, a drive that comes and goes, and a scan while a deck plays on the Inpulse 500, with no audible fault and no late blocks.
- **In the loop's sandbox (pass 9):** every test that doesn't start `kool_spin` passed, and `ks_library_args_fuzz` passed its million runs under `fuzz`.

## Deviations and choices

None of these departs from the spec. Each is a reading of something the spec leaves open, and is recorded in the plan's notes:

- **A file whose status can't be taken:** it gets the same `<path>: can't list: <why>` line as an unlisted subfolder. Requirement 21 says the two are "the same". A file that has gone since it was listed (`ENOENT`), or a dangling link, gets no line.
- **The offline message for an empty folder:** `<folder>: offline: it holds no music files, but the library has <n> files in it; to empty it, remove the music folder and add it again`.
- **Subfolders that vanish or become links** between the listing and opening them (`ENOENT`, `ELOOP`, `ENOTDIR`) count as gone, not unlisted. A `readdir()` error partway through a folder keeps what was already listed and marks that folder unlisted.
- **One line for many files:** a failed `connect` or a lost reader gives exactly one line, with no `unavailable:` line for each file it leaves. `NotSupported` gives one line, for the file it answered.
- **An `Error` other than `Refused`, `Unavailable`, or `NotSupported`:** the file is unavailable at once, without a retry.
- **Moves never take a missing row that a request names**, a file back at its own path but changed. Otherwise a new file read before it could take its row.
- **`SessionReader`:** it counts the 10 s quiet from the last answer, or from the `start_read()` that made one owed. `next_read()`'s `InvalidArgument` (nothing owed) maps to `Other`; other errors map to `Lost`.
- **Folders named twice:** `ks-library scan` keeps the folders as given, and `scan()` removes duplicates. `--long` with `scan` is a usage error.
- **File size:** `src/library/scan.cpp` is 438 lines, a little over the plan's "~400"; reading went into `reading.cpp`.

## Documents

- **ADR 0004** changed with the spec (`6999322`), and §5 again with the path limit (`157fa6f`).
- **`CLAUDE.md`:** step 4 in the status (requirement 32), with the walk through descriptors and the `tsan` suppression; and, from the loop's learnings, that a sandbox-blocked test can fail waiting for `supervisor.sock` without saying `Operation not permitted`. The loop's third learning, about `next_read()`, isn't added: `session.h` already documents it.

## Protected paths

This PR changes protected files, and needs the `protected-paths-approved` label: `specs/scanner/spec.md`, `docs/adr/0004-library-and-analysis.md`, `CLAUDE.md`, `docs/hardware/`, `tests/acceptance/scanner/`, and `tests/acceptance/library-core/` (schema versions counted from `kSchemaVersion`, and the arguments fuzzer taught `scan`, with seed inputs for each command). Each was changed interactively or by the maintainer; none of the loop's commits (`496e785` to `f19b9ec`) touches one.

🤖 Generated with [Claude Code](https://claude.com/claude-code)

https://claude.ai/code/session_01SGcm8PDtnQ143bNxkqqz97
