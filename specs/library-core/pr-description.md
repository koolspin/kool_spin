# Library core (Phase 2, step 2)

## Summary

`ks::library` and `ks-library` now own the library database. A writer:
- opens `library.db` in a private library folder, with the state folder's rules;
- takes the writer's lock beside it;
- checks that the file is ours (`application_id` `KSPN`) and not newer than the program, before writing anything;
- backs it up with `VACUUM INTO` when one is due (daily, and always before a migration), keeping five;
- brings it up to date with numbered migrations, each in its own transaction;
- then sets WAL, `synchronous=FULL`, and `foreign_keys`.

Readers take no lock. A reader that finds an older database migrates it through the writer's lock first. Schema version 1 is the `music_folders` table. `ks-library folder add`, `folder remove`, and `folder list [--long]` manage it, with exit statuses 0, 1, and 2 as for `ks-play`.

Spec: `specs/library-core/spec.md`. Plan with per-pass notes: `specs/library-core/plan.md`. The loop built it in eleven passes. A twelfth pass blocked on the sandbox's sockets, so this handoff was written outside the loop, after the full workflows passed there.

## Checks

On Linux, outside the sandbox, with every commit on this branch:

- `cmake --workflow --preset debug`: 799 of 799 tests;
- `cmake --workflow --preset asan`: 799 of 799;
- `cmake --workflow --preset rtsan`: 801 of 801 (the extra two are rtsan guardrails);
- `tools/lint.sh`: clean.

The loop also ran the library tests under `tsan`, and built and ran `ks_library_args_fuzz` under `fuzz` (pass 11). CI runs every preset in full.

Before the loop ran, the acceptance tests were checked against a throwaway implementation, and against 23 mutations of it, of which 21 were caught. One survivor was a relative `--library-dir` resolved against `/`; a test for it was added before the loop ran (63c3341). The other is a known gap: a failed `VACUUM INTO` leaving its `.tmp` file, which needs a full disk to reach.

## What was built, task by task

1. **The library folder's path** (`src/library/paths.cpp`, requirement 3): a copy of the state folder's helpers, with `XDG_DATA_HOME` or `.local/share` on Linux and `Library/Application Support` on macOS.
2. **`describe()` names the folder's option** (`src/ipc/state_dir.cpp`): a defaulted `option` parameter, so `ks::library` can say `--library-dir`. Existing callers are unchanged. This is the branch's only change outside `ks::library` and `ks-library`.
3. **A writer up to the version check** (`src/library/database.cpp`, `src/library/open.{h,cpp}`): the folder, the lock (held in `Database::State`, declared first so it outlives the connection), and the identity and version probe. Every SQLiteCpp exception becomes an `OpenFailure`.
4. **Migrations and the connection's settings:** the list is checked to be 1..n first. Each migration runs in its own `BEGIN IMMEDIATE` … `COMMIT`, then WAL is set and checked.
5. **The reader:** an absent folder or `library.db` is an empty library, and nothing is created. An older database goes through `open_writer()` in a scope, and `Locked` there becomes `NeedsUpgrade` with the holder's PID.
6. **Music folders** (`src/library/folders.cpp`): canonical paths, a UTF-8 and control-character check, and component-wise nesting (so `/music2` isn't inside `/music`). The check and the insert share one transaction. Messages quote paths with `\xNN` escapes, so each stays one line.
7. **Backup names and the backups folder** (`src/library/backups.{h,cpp}`): the exact `library-YYYYMMDDTHHMMSSZ.db` pattern, listing, and when one is due (the closed interval `[now − 24 h, now]`; a future backup doesn't count). Also which backups to remove.
8. **Making a backup:** `mkdir` 0700, leftover `.tmp` files removed, `VACUUM INTO` with the path bound, then fsync (`F_FULLFSYNC` on macOS), rename, fsync the folder, and the oldest beyond five removed. A failed backup is a warning, or an `OpenError::Backup` before a migration.
9. **The command-line parser** (`src/apps/library/options.cpp`): it touches nothing but its arguments, and every error is one line.
10. **`run()` and `main_entry()`** (`src/apps/library/run.cpp`): `--long` prints times with chrono `std::format`.
11. **The whole suite:** nothing needed fixing. The loop also checked macOS portability by reading the code.

New unit tests: `ks_library_tests` (`tests/library/`) and `ks_library_app_tests` (`tests/library_app/`). They use temporary folders only, never the user's home.

## After the loop

The maintainer reviewed the plan, and Claude reviewed the plan and the code. That review found one bug, fixed in 6be328a:

- **A symbolic link as the backups folder:** the folder sync opened `backups/` with `O_NOFOLLOW`. When `backups` was a symbolic link to a folder, every backup was written into the folder, and then reported as `Failed` with a warning, because the folder sync failed. Before a migration, this refused the migration. Everything else that writes backups follows the link, so the sync now does too, for folders only; files are still opened with `O_NOFOLLOW`. New unit section: "a backups folder that is a symbolic link to one" in "Library backups: making one". It fails without the fix.

CI then failed two acceptance tests. At the maintainer's request, the fix is in the protected test itself:

- **"Library: killed mid-backup" and "Library: killed mid-migration"** failed on Linux `release` and on macOS `release`, `asan`, and `tsan`, only on `CHECK(during >= 10)`: just 3 to 9 of the 20 random kills landed while the helper was working. Every integrity check passed. Each test timed one unkilled run, then drew kill delays from zero up to that time. On CI the timed runs were consistently longer than the part of a run a kill can interrupt, so most kills came after the helper had ended.
- **A first fix (3de81d5)** timed three runs and used the shortest, then killed until 20 kills had landed, within 60 attempts. macOS `release` still landed only 13 of 60 in mid-migration. So the timed runs weren't just occasionally paused; they were consistently longer than the work.
- **The fix now:** a kill that comes after the helper has ended shows that the work took less than that delay, so the window shrinks to it. The kills then close in on the work's real length, wherever the rest of the measured time goes. An unkilled run must now also exit 0. Each failure message now also shows the shortest timed run and the final window.
- **Checked by simulation:** with the timed window multiplied by five, 3de81d5 failed both tests in each of three runs (6 to 16 of 20, CI's pattern), and this version passed all three. "Killed 20 times during it" is still what the spec says, and each attempt still checks integrity as before.

Left as they are, as reasonable readings of the spec:

- **A backup file already there with this second's name** counts as the backup (`None`, not `Made`), and a migration proceeds behind it without the file being checked. Two writers can't race for it, since both hold the lock in turn, so this file can only come from a writer earlier in the same second.
- **An existing `backups` folder's mode isn't checked.** The library folder above it has already passed the state folder's rules, so no one else can write to it.
- **`--help` must be the only argument.** `ks-library folder list --help` is a usage error. The spec only says what `--help` alone does.

## How each `[auto]` criterion is covered

| Criterion | Test | Status |
|---|---|---|
| The path | "Library folder: the path" | passes |
| The rules | "Library folder: created private, refused otherwise" | passes |
| A new database | "Library database: a new one" | passes |
| Not ours | "Library database: not ours" | passes |
| Newer | "Library database: newer than the program" | passes |
| Migrations | "Library database: migrations" | passes |
| A reader that finds an older version | "Library database: a reader and an older version" | passes |
| One writer | "Library database: one writer" | passes |
| Added times | "Library database: when a folder was added" | passes |
| When | "Library backups: when" | passes |
| The copy | "Library backups: a complete copy" | passes |
| Five kept | "Library backups: five kept" | passes |
| A failed backup | "Library backups: a failed backup" | passes |
| Adding and listing | "ks-library: adding and listing folders" | passes |
| Refused | "ks-library: folders refused" | passes |
| Removing | "ks-library: removing folders" | passes |
| Usage | "ks-library: usage" | passes |
| Failures | "ks-library: failures" | passes |
| The parser | `ks_library_args_fuzz` | passes under `fuzz` (pass 11) |
| Mid-write | "Library: killed mid-write" | passes |
| Mid-migration | "Library: killed mid-migration" | passes |
| Mid-backup | "Library: killed mid-backup" | passes |
| The earlier steps' tests | the full workflows | pass, unchanged, outside the sandbox |
| Every CI configuration | all of the above on macOS arm64 | **only CI can check this**; the loop builds on Linux only |

## Deviations from the spec or plan

None from the spec. The public headers are as the spec commit declared them. The plan's choices are recorded under each task in `plan.md`. The ones a reviewer is most likely to look at:

- **A relative `--library-dir`** is resolved by the parser against the working directory. If the working directory can't be read, it stays relative, and `run()` refuses it with status 1.
- **`application_id` 0 with a nonzero version, or a negative version,** is `NotOurs`.
- **A lock failure other than `EAGAIN`** is `OpenError::Database`, not `Locked`.
- **`--library-dir` always takes the next argument as its value,** even one starting with `-`, as `getopt` does.

## Decisions (from the plan)

- **`describe()` gets an option parameter,** so the folder's problems are worded in one place.
- **Identity and version are checked before the first write,** including before `journal_mode=WAL`, so a refused file stays byte for byte unchanged with no `-wal`.
- **The lock lives in `Database::State`,** so destroying the `Database` releases it.
- **A reader that migrates** reports the writer's backup outcome.
- **`added_at` is truncated** to whole seconds (`floor`).
- **"Within the 24 hours before now"** is the closed interval `[now − 24 h, now]`.
- **A backup before a migration comes after the identity check,** and only at version 1 or above, so a new database never gets one and another program's database is never copied.

## Learnings worth adding to `CLAUDE.md`

- **The full acceptance suite takes over ten minutes serially.** In a loop, `ctest -L acceptance -j4` in the background is quicker, and a feature that adds a new library can rerun only its own tests between tasks (`-R`).
- **clang-tidy doesn't count `REQUIRE(opt.has_value())` as a check** before `*opt`. Use `value_or()` after it.
- **clang-tidy rejects `from_chars(text.data(), text.data() + n)`** as pointer arithmetic. Parse fixed-width digits by hand, or through a span.
- **The first chrono `std::format` in the repo** is `run.cpp`'s `--long`. libc++ has supported it since 17, but this pull request's macOS jobs are its first test there.

## `[manual]` acceptance criteria

- [ ] **By hand,** on Linux and macOS: with no `--library-dir`, `ks-library folder add ~/Music` creates the library in the default folder; `folder list` shows it; a second terminal's `folder add` during a long write is refused with the first's process ID.

The last check needs a long write, which `ks-library` doesn't have yet: each command writes a single row. The acceptance tests' helper can stand in for the first terminal. It holds the writer's lock for up to 60 s and writes its own PID into the lock file, as `ks-library` does:

    build/debug/tests/acceptance/library-core/ks_library_helper lock <library folder>

With it running, `ks-library folder add` in a second terminal should be refused, naming the helper's PID. The library folder is `~/.local/share/kool_spin` on Linux, and `~/Library/Application Support/kool_spin` on macOS. `flock(1)` isn't a substitute: it doesn't write a PID, so the error would name whichever writer last held the lock.
