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

## Results in the loop's sandbox (Linux, pass 9)

- **`debug`, `asan`, and `rtsan`, every test but the acceptance tests:** all pass: 351 in `debug`, 350 in `asan`, and 352 in `rtsan`. There are no sanitizer reports beyond the `ks_rtsan_canary` guardrail's intended ones.
- **`tools/lint.sh`:** clean.
- **Scanner acceptance tests:** every one that doesn't start `kool_spin` passes in `debug`, 17 in all, including "ks-library scan: usage" and "a rescan of 10,000 unchanged files" (0.9 s in `debug`). "Scanner: timing a rescan of 10,000 unchanged files" is `[hardware]` and skips itself.
- **The complete workflows** (`cmake --workflow --preset <preset>`): these fail in the sandbox only on tests that start `kool_spin`. Each one either says `can't open the supervisor socket: Operation not permitted` or fails waiting for `supervisor.sock` to appear. That's 158 tests in each of `debug`, `asan`, and `rtsan`: the three `ks-library scan:` tests, plus every earlier suite that starts `kool_spin` (Library jobs, `ks-library read`, Logs, Journal, Restart, Hang, Supervisor socket, tracks, and crash, State locks and orphan, Relaunch, `ks-play`). None of those earlier suites changed on this branch.

## What the maintainer needs to run

- **Outside the sandbox, on Linux and macOS:** the full workflows, in particular `ks_scanner_kool_spin_acceptance_tests`:
  - "ks-library scan: real files";
  - "ks-library scan: a worker crash flags its file";
  - "ks-library scan: without kool_spin".
- **`[hardware]`:** "Scanner: timing a rescan of 10,000 unchanged files" under `tools/hardware.sh`, on the Linux desktop and the MacBook, in `release` (under 2 s).
- **`[manual]`:**
  - **Real music,** on Linux and macOS: a first scan of the full library, a rescan that reads nothing, then retags (one keeping the modification time), renames and moves, and a deletion, counted `changed`, `moved`, and `missing`.
  - **A drive that comes and goes:** unplugged, the folder is offline and its files are left; plugged back in, a scan reads nothing.
  - **While playing,** on the Inpulse 500: a first scan of several hundred files while a deck plays, with no audible fault and no rise in `late_blocks`.
- **Documents:** `CLAUDE.md`'s status, to record step 4 (requirement 32). ADR 0004 changed with the spec (`6999322`).

## Deviations and choices

None of these departs from the spec. Each is a reading of something the spec leaves open, and is recorded in the plan's notes:

- **A file whose status can't be taken:** it gets the same `<path>: can't list: <why>` line as an unlisted subfolder. Requirement 21 says the two are "the same".
- **The offline message for an empty folder:** `<folder>: offline: it holds no music files, but the library has <n> files in it; to empty it, remove the music folder and add it again`.
- **Subfolders that vanish or become links** between the listing and opening them (`ENOENT`, `ELOOP`, `ENOTDIR`) count as gone, not unlisted. A `readdir()` error partway through a folder keeps what was already listed and marks that folder unlisted.
- **One line for many files:** a failed `connect` or a lost reader gives exactly one line, with no `unavailable:` line for each file it leaves. `NotSupported` gives one line, for the file it answered.
- **An `Error` other than `Refused`, `Unavailable`, or `NotSupported`:** the file is unavailable at once, without a retry.
- **Moves never take a missing row that a request names**, a file back at its own path but changed. Otherwise a new file read before it could take its row.
- **`SessionReader`:** it counts the 10 s quiet from the last answer, or from the `start_read()` that made one owed. `next_read()`'s `InvalidArgument` (nothing owed) maps to `Other`; other errors map to `Lost`.
- **Folders named twice:** `ks-library scan` keeps the folders as given, and `scan()` removes duplicates. `--long` with `scan` is a usage error.
- **File size:** `src/library/scan.cpp` is 438 lines, a little over the plan's "~400"; reading went into `reading.cpp`.

## Learnings worth adding to `CLAUDE.md`

- **A deep walk must go through descriptors** (`openat`, `fdopendir`, `fstatat`), never full paths. macOS limits a path in one system call to 1,024 bytes, and a full path over 4,096 bytes fails with `ENAMETOOLONG` on Linux.
- **A client of `next_read()` must never call it when no answer is owed.** It returns at once, with `InvalidArgument` from `client::Session`. Sleep until the next retry is due instead.
- **Reading the sandbox's CTest output:** a failure from a sandbox-blocked test can show up as `supervisor.sock` never appearing, with no `Operation not permitted` in the output. Grep `LastTest.log` for both when sorting failures.
