# Feature: Library core (step 2)

- **Status:** Approved by the maintainer on 2026-12-06. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 2 (ADR 0004 §11)
- **Built by:** loop

## Goal

Create the library database and the program that owns it. `ks-library` opens `library.db` in a private folder, takes the writer's lock, backs the database up when one is due, brings its schema up to date with numbered migrations, and manages the library folders. A writer killed at any moment leaves the database consistent, and the next command carries on from it.

## Context

- **ADRs that apply:**
  - **ADR 0004 §1:** `ks-library` owns the database, through `ks::library`, a library with no Qt that the UI hosts from Phase 3. One writer, holding a lock beside the database; any number of read-only readers, which take no lock.
  - **ADR 0004 §5:** library folders are the folders the user adds; scanning them is step 4.
  - **ADR 0004 §6:** where `library.db` lives, the state folder's rules for its folder, hand-written SQL, numbered migrations, WAL with `synchronous=FULL`, a newer database refused, backups with `VACUUM INTO` (five kept, a failure only a warning).
  - **ADR 0002 §6:** one process owns the database.
  - **ADR 0001:** SQLite and SQLiteCpp.
- **What exists:**
  - **The dependencies** (step 1, `tests/deps/`): SQLite with FTS5, and SQLiteCpp, from vcpkg.
  - **`ks::ipc`** (`specs/state-folder/spec.md`): `open_state_directory()`, `check_state_directory()`, `describe()`, and `judge_file_system()`, which apply the state folder's rules to a folder; `LockFile` and `probe_lock()`, which take and report a lock with its holder's process ID.
  - **`ks-play`** (`specs/ks-play/spec.md`): the model for a command-line program: a library holding everything but `main()`, a parser that touches nothing so it can be fuzzed, and exit statuses 0, 1, and 2.
- **Nothing here needs `kool_spin`.** Step 2's commands don't use workers. `ks-library` first connects to the supervisor in step 3, for the commands that do.
- **The maintainer's design choices** (2026-12-06):
  - schema version 1 holds only what this step uses; each later step adds its tables with a migration of its own;
  - a writer backs up when the newest backup is more than a day old, and always before a migration;
  - a library folder must exist when it's added, is stored with symbolic links resolved, and can't be inside, or contain, another library folder;
  - each music folder records when it was added, which `folder list --long` shows. It's in schema version 1 because a later migration couldn't know the times of folders already added.
- **This spec amends** ADR 0004 §6 (requirement 31): the ADR says the writer backs up "at start", which for a command-line program means at every write command.
- **The API exists before the code:** the acceptance tests compile against the public headers, whose bodies are stubs until the loop builds them, so every acceptance test fails until then.
- **Terms:**
  - the *library folder* is the folder holding `library.db` (ADR 0004 §6);
  - a *library folder* in the plural, or a *music folder*, is one the user adds to the library (ADR 0004 §5). The spec says *music folder* for these wherever the two could be confused, and the commands say `folder`.

## Requirements

### `ks::library` and `ks-library`

1. **`ks::library`** is a static library in `src/library/`, with its public headers in `<ks/library/...>`. It links SQLite, SQLiteCpp, and `ks::ipc`, and nothing else from the project's dependencies: no Qt, FFmpeg, TagLib, or the engine. Nothing in it runs on an audio thread, and no `KS_NONBLOCKING` function calls it.
2. **`ks-library`** is the program, in `src/apps/library/`: a library (`ks::library_app`) holding everything but argument handling, and a thin `main.cpp`, as for `ks-play`. It's built into `bin/`, next to `kool_spin`. Only `ks-library` and tests link `ks::library`.

### The library folder

3. **`ks::library::library_directory_path(home, xdg_data_home, account_home)`** works out the path, as `ks::ipc::state_directory_path()` does. Each value may be missing, and one that isn't an absolute path counts as missing:
   - **Linux:** `<xdg_data_home>/kool_spin`, or else `<home>/.local/share/kool_spin`, or else the same under `account_home`;
   - **macOS:** `<home>/Library/Application Support/kool_spin`, or else the same under `account_home`.

   With none, there's no path. `default_library_directory_path()` passes `HOME`, `XDG_DATA_HOME`, and the effective user's home directory from the user database, which it reads only if it's needed.
4. **Which folder:** `--library-dir <path>`, if given, resolved against the working directory; otherwise the default. The choice records whether `--library-dir` named the folder. With no folder at all (no `--library-dir`, and no default path), a command fails with status 1.
5. **The state folder's rules** (`specs/state-folder/spec.md` requirements 3 and 4) apply to the library folder, with `--library-dir` in the place of `--state-dir`:
   - **A writer** (requirement 7) creates it and any missing parents, each with mode 0700, through `ks::ipc::open_state_directory(path, named)`.
   - **A reader** creates nothing, and checks it with `check_state_directory()`. A library folder that doesn't exist is an empty library (requirement 9).
   - **A folder they refuse** (not a directory, owned by another user, writable by the group or others, on a network file system, or on FUSE without `--library-dir`) fails the command with status 1. Unlike the state folder, this isn't a warning: the library has nowhere else to go. The error says why, as `describe()` does, and names `--library-dir`, not `--state-dir`, as the fix for FUSE.

### Opening the database

6. **The files,** all in the library folder:
   - `library.db`, the database, with SQLite's `library.db-wal` and `library.db-shm` beside it;
   - `library.lock`, the writer's lock (`ks::ipc::LockFile`, named `library`);
   - `backups/`, the backups (requirements 14 to 19).
7. **A writer** is a command that may change the database. It opens it in this order, and stops at the first failure with status 1, before any later step:
   1. the library folder (requirement 5);
   2. the lock: `LockFile::acquire(folder, "library")`. If another process holds it, the error gives the holder's process ID, from the lock file, if it has one;
   3. `library.db`, created if it doesn't exist, read and write;
   4. its identity and version (requirements 10 and 11);
   5. a backup, if one is due (requirement 15);
   6. migrations, if the version is older than the program's (requirement 12);
   7. the connection's settings (requirement 8).

   It holds the lock until it closes the database.
8. **A connection's settings:** `journal_mode=WAL`, `synchronous=FULL`, `foreign_keys=ON`, and a busy timeout of 5 s, so that a writer and a reader that meet in a checkpoint wait rather than fail.
9. **A reader** is a command that only reads (`folder list`). It takes no lock, and runs while a writer holds it. It opens `library.db` read-only, and checks its identity and version (requirements 10 and 11). Then:
   - **no library folder, or no `library.db` in it:** the library is empty. The reader creates nothing, and its command acts on an empty library;
   - **the program's version:** it reads;
   - **an older version:** it closes the database, opens it as a writer (requirement 7), which migrates it, closes that, and opens it read-only again. If another process holds the lock, the command fails with status 1, and the error gives the holder's process ID and says the library needs upgrading.
10. **Identity:** `PRAGMA application_id` is `kApplicationId`, 0x4B53504E (`KSPN`). Opening refuses, with status 1 and without changing the file:
    - a file that isn't a SQLite database;
    - a database whose `application_id` is another value;
    - a database whose `application_id` is 0 and that already has tables: someone else's.

    A database with `application_id` 0, `user_version` 0, and no tables is new: an empty file, or one that a writer created in an earlier, interrupted command. Migration 1 sets its `application_id`.
11. **Version:** `PRAGMA user_version` is the schema's version. `kSchemaVersion` is 1. A database whose version is greater is refused, with status 1 and an error naming both versions, by a writer and a reader alike, before anything is written: no backup, no migration, and no change to its settings.

### Migrations

12. **Numbered, in order:** migration *n* takes a database from version *n* − 1 to *n*. Each runs in a transaction of its own (`BEGIN IMMEDIATE`), which also sets `user_version` to *n*, and, for migration 1, `application_id`. A migration that fails is rolled back: the database stays at version *n* − 1, the command fails with status 1, and the error names the migration. The migrations are hand-written SQL in `ks::library`, and the list a writer applies can be given to `open_writer()` (requirement 28), so that tests can apply lists of their own.
13. **Schema version 1** holds only the music folders:

    ```sql
    CREATE TABLE music_folders (
        id       INTEGER PRIMARY KEY,
        path     TEXT NOT NULL UNIQUE,
        added_at INTEGER NOT NULL
    ) STRICT;
    ```

    `added_at` is when the folder was added, in whole seconds since the Unix epoch (UTC), from the writer's clock (requirement 19).

    Later steps add their tables, each with a migration of its own (files and tags, tracks, failures, and so on).

### Backups

14. **Where:** `backups/` in the library folder, created with mode 0700 when the first backup is made. A backup is named `library-<time>.db`, where `<time>` is the UTC time it was made, as `YYYYMMDDTHHMMSSZ` (for example `library-20261206T153000Z.db`). Only files whose names match that pattern exactly are backups: nothing else in the folder is read, changed, or removed.
15. **When one is due:** a writer makes a backup after checking the database's identity and version (requirement 7), if the database is at version 1 or later, and either:
    - a migration is about to run; or
    - no backup is dated within the 24 hours before now. A backup dated in the future doesn't count.

    A new database, at version 0, has nothing worth backing up. A reader that becomes a writer to migrate (requirement 9) makes the backup before its migration.
16. **How:** `VACUUM INTO` a temporary file in `backups/`, named `library-<time>.db.tmp`; then `fsync()` on it, a rename to its final name, and `fsync()` on the folder. A backup is a complete, consistent copy that opens on its own. If a backup with that name already exists (a second in the same second), none is made.
17. **Five kept:** after a backup, the writer removes the oldest backups, by the time in their names, until five are left. It also removes any `library-*.db.tmp` that a killed writer left behind.
18. **A failed backup** (a full disk, a `backups` that isn't a folder or can't be written, or `VACUUM INTO` failing) is a warning, and the command carries on, unless a migration is about to run. Then the command fails with status 1, before migrating: the migration is the change a backup is for. A failed backup leaves no temporary file.
19. **The time** comes from `std::chrono::system_clock`, and `open_writer()` takes it as a parameter (requirement 28), so tests can set it. It dates backups and music folders' `added_at`.

### Music folders

20. **`ks-library folder add <path>`** is a writer. The path is resolved against the working directory, and must name a directory that exists, through symbolic links. It's stored canonical: absolute, with symbolic links, `.`, and `..` resolved (`std::filesystem::canonical()`). Refused, with status 1:
    - a path that doesn't exist, or isn't a directory;
    - a canonical path that isn't valid UTF-8, or that contains a control character (U+0000 to U+001F, or U+007F): `folder list` prints one path per line;
    - a folder inside a music folder already in the library, or one that contains one. "Inside" compares whole path components: `/music2` isn't inside `/music`.

    A new folder's `added_at` is the writer's time. Adding a folder that's already in the library changes nothing, its `added_at` included, and succeeds. Standard output gets one line: `added <path>`, or `already in the library: <path>`, with the canonical path.
21. **`ks-library folder remove <path>`** is a writer. The path is resolved against the working directory, lexically, without following symbolic links, since the folder may have gone. It removes the music folder whose stored path is that path. If none is, and the path exists, it removes the one whose stored path is its canonical path. If neither matches, the command fails with status 1, and changes nothing. Standard output gets one line: `removed <path>`, with the stored path. What happens to a removed folder's files is the business of step 4, which adds files.
22. **`ks-library folder list [--long]`** is a reader. It prints the music folders' stored paths, one per line, sorted by their bytes, and nothing else. With `--long`, each line is the folder's `added_at` in UTC, as `YYYY-MM-DDTHH:MM:SSZ`, two spaces, and the path, in the same order. An empty library prints nothing, and succeeds.

### The command line

23. **`ks-library [--library-dir <path>] <command> [<argument>...]`**, with `--library-dir` allowed anywhere on the line, once. The commands are `folder add <path>`, `folder remove <path>`, and `folder list [--long]`; `--help` prints the usage to standard output and exits with status 0.
24. **Parsing touches nothing:** the parser (`ks::library_app::parse()`) reads only its arguments and the working directory it's given, as `ks-play`'s does, so that it can be fuzzed.
25. **Output:** standard output gets only the lines requirements 20 to 22 give. Everything else goes to standard error, one line each, starting `ks-library: `. Warnings start `ks-library: warning: `.
26. **Exit statuses:** 0 for success; 1 for a failure; 2 for a usage error (no command, an unknown command, a missing or extra argument, an empty path, an unknown option, `--long` twice or with any command but `folder list`, `--library-dir` twice or without a value), with a line starting `ks-library: ` and a pointer to `--help`, before anything is opened or created.
27. **Signals:** `ks-library` installs no handlers. `SIGINT`, `SIGTERM`, and `SIGKILL` end it at once, which requirement 30 makes safe.

### The API

28. **`<ks/library/database.h>`** holds, at least:
    - `kApplicationId`, `kSchemaVersion`, and the `Migration` type: a version and its SQL;
    - `migrations()`: the program's own list, migrations 1 to `kSchemaVersion`;
    - `open_writer(folder, named, now, migrations)` and `open_reader(folder, named)`, which follow requirements 5 to 19 and return a database, or an error that says why;
    - the database: the SQLiteCpp connection it wraps, its schema version, and whether a backup was made or failed, with the warning.

    `<ks/library/folders.h>` holds the music-folder operations of requirements 20 to 22, on an open database, without printing anything. `<ks/library/paths.h>` holds requirement 3's functions. The acceptance tests fix these headers' names and the declarations they use; the build may add to them.
29. **Errors** are values, not exceptions: SQLiteCpp's exceptions are caught inside `ks::library`, and become an error that names what failed, such as the file, the migration, or SQLite's message.

### Killed at any moment

30. **Consistency:** every change to the database is a transaction, so a writer killed at any moment, by `SIGKILL` or a power cut that its storage survives, leaves the database as it was before, or after, each transaction. The next writer opens it, and its lock is free: the lock dies with its holder. This holds for a migration (requirement 12) and a backup (requirement 16) too: a killed backup leaves at most a temporary file, which the next backup removes, and never a damaged `library-<time>.db`.

### The ADR

31. **ADR 0004 §1 and §6** say (done with this spec, since a loop can't edit ADRs) that a writer backs up when the newest backup is more than 24 hours old, and before any migration; that a failed backup is a warning, except before a migration, which it stops; and that read-only commands migrate an older database through the writer's lock (requirement 9).

## Acceptance criteria

The tests are in `tests/acceptance/library-core/`. Each uses library and music folders of its own, in a temporary directory, never the user's, and sets `HOME` and `XDG_DATA_HOME` when it runs `ks-library` without `--library-dir`. None starts `kool_spin`, so all of them run in the build loop's sandbox. Tests that run `ks-library` run the built executable, and check its exit status, standard output, and standard error separately.

The library folder (`library_dir_test.cpp`):

- [ ] `[auto]` **The path:** every combination of missing, relative, and absolute values gives what requirement 3 says, on each platform. (test: "Library folder: the path")
- [ ] `[auto]` **The rules:** a writer creates missing parents with mode 0700; a file, a folder the group or others can write, and a dangling link are refused with status 1 and unchanged, by a writer and a reader; a reader creates nothing, and with no library folder `folder list` prints nothing and exits 0. A relative `--library-dir` is resolved against the working directory. With no `--library-dir`, `HOME` and `XDG_DATA_HOME` in the test's directory decide the folder. (test: "Library folder: created private, refused otherwise")

The database (`database_test.cpp`), through the API:

- [ ] `[auto]` **A new database:** `open_writer()` on an empty folder creates `library.db` at version 1, with `application_id` `KSPN`, `journal_mode` `wal`, an empty `music_folders` with the columns requirement 13 gives, and no backup; on its connection, `synchronous` is 2 and `foreign_keys` 1. An empty `library.db` file is treated the same. (test: "Library database: a new one")
- [ ] `[auto]` **Not ours:** a text file, a SQLite database with another `application_id`, and one with `application_id` 0 and a table, are refused by `open_writer()` and `open_reader()`, byte for byte unchanged, with no backup and no `-wal` left behind. (test: "Library database: not ours")
- [ ] `[auto]` **Newer:** a database at version 2, with `application_id` `KSPN`, is refused by both, with an error naming versions 2 and 1, byte for byte unchanged, and no backup. (test: "Library database: newer than the program")
- [ ] `[auto]` **Migrations:** with a test list of three migrations, a version 1 database is taken to 3, each step in its own transaction; a third migration that fails leaves version 2 and none of the third's changes, and the error names migration 3; `open_reader()` with the program's list on a database written before migration 1 ran (version 0, no tables) treats it as new. (test: "Library database: migrations")
- [ ] `[auto]` **A reader that finds an older version** migrates it through the lock, and then reads; with the lock held by another process, it fails, and the error gives that process's ID. (test: "Library database: a reader and an older version")
- [ ] `[auto]` **One writer:** while a child process holds the writer's lock, `open_writer()` fails with the child's process ID, and `open_reader()` succeeds and reads what the child committed; once the child exits, `open_writer()` succeeds. (test: "Library database: one writer")
- [ ] `[auto]` **Added times:** through the API, a folder added with the clock set to 2026-12-06 15:30:00 UTC has `added_at` 1796571000, and adding it again with a later clock leaves it. (test: "Library database: when a folder was added")

Backups (`backups_test.cpp`), through the API with a set clock:

- [ ] `[auto]` **When:** a new database makes none; the next writer makes one; one 23 hours later makes none, and one 25 hours later makes one; a writer about to migrate makes one whatever the time, before migrating; a backup dated a day in the future doesn't count. (test: "Library backups: when")
- [ ] `[auto]` **The copy:** a backup opens on its own, passes `PRAGMA integrity_check`, and has the music folders the database had; its name is `library-<time>.db` with the set clock's UTC time. (test: "Library backups: a complete copy")
- [ ] `[auto]` **Five kept:** after eight backups, on eight days, the five newest remain; a `library-*.db.tmp`, and files that don't match the pattern (`notes.txt`, `library-today.db`), are removed and kept respectively. (test: "Library backups: five kept")
- [ ] `[auto]` **A failed backup:** with `backups` a file, a writer that needs no migration warns, and succeeds; one about to migrate fails, and the database stays at its version. No temporary file is left. (test: "Library backups: a failed backup")

Music folders (`folders_test.cpp`), through `ks-library`:

- [ ] `[auto]` **Adding and listing:** `folder add` with an absolute path, a relative one, and one through a symbolic link prints `added` and the canonical path; `folder list` prints them sorted; adding one again prints `already in the library:` and exits 0. `folder list --long` prints the same folders in the same order, each with a time in the form requirement 22 gives, no earlier than the second before its `folder add` ran and no later than the second after; adding a folder again doesn't change its time. (test: "ks-library: adding and listing folders")
- [ ] `[auto]` **Refused:** a path that doesn't exist, a file, a folder inside a music folder, and one containing one exit with status 1, a line on standard error, nothing on standard output, and no change to `folder list`; `/music2` beside `/music` is accepted. On Linux, a folder whose name isn't valid UTF-8, and one whose name has a newline, are refused. (test: "ks-library: folders refused")
- [ ] `[auto]` **Removing:** a folder is removed by its stored path, by a relative path, through a symbolic link to it, and after it has been deleted from the disk; an unknown path exits with status 1 and changes nothing. (test: "ks-library: removing folders")

The command line (`cli_test.cpp`):

- [ ] `[auto]` **Usage:** each of these exits with status 2, with a line starting `ks-library: ` on standard error, nothing on standard output, and no library folder created: no command; `folder` alone; an unknown command; `folder add` and `folder remove` without a path, and with two; an empty path; `folder list extra`; `folder list --long --long`; `folder add --long <path>`; `folder list --short`; `--library-dir` twice, and without a value. `--help` exits 0 with the usage on standard output. (test: "ks-library: usage")
- [ ] `[auto]` **Failures:** with the lock held by another process, `folder add` exits 1 and its error has that process's ID, while `folder list` succeeds; with a newer database, both exit 1; with a library folder that others can write, both exit 1 and name the problem. (test: "ks-library: failures")
- [ ] `[auto]` **The parser:** a fuzz target feeds `parse()` arbitrary arguments; it never crashes, and every success has a command. Run under the `fuzz` preset only. (fuzz target: `ks_library_args_fuzz`)

Killed at any moment (`killed_test.cpp`), with a helper program the tests build, which opens the database through `ks::library` and writes in a loop, printing each committed transaction's number:

- [ ] `[auto]` **Mid-write:** the helper commits transactions of 1,000 rows each; killed with `SIGKILL` 50 times, at random moments, each time the next `open_writer()` succeeds at once, `PRAGMA integrity_check` says `ok`, every transaction is all there or not at all, and every transaction the helper reported is there. (test: "Library: killed mid-write")
- [ ] `[auto]` **Mid-migration:** with a test migration that inserts 200,000 rows, killed 20 times during it: the database is at the earlier version with none of its rows, or the later one with all of them. (test: "Library: killed mid-migration")
- [ ] `[auto]` **Mid-backup:** with a database of about 50 MB, killed 20 times during its backup: every `library-<time>.db` in `backups/` passes `PRAGMA integrity_check`, and the next backup leaves no temporary file. (test: "Library: killed mid-backup")

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged.
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [ ] `[manual]` **By hand,** on Linux and macOS: with no `--library-dir`, `ks-library folder add ~/Music` creates the library in the default folder; `folder list` shows it; a second terminal's `folder add` during a long write is refused with the first's process ID.

## Out of scope

- **Connecting to `kool_spin`,** library jobs, and workers: step 3.
- **Files, tags, tracks, scanning,** and what removing a music folder does to its files: step 4. Requirement 13's table is all that schema version 1 holds. Step 4's spec must also decide:
  - **a music folder that is offline:** an unplugged drive can leave an empty mount point, or come back at another path (`/Volumes/Music 1` on macOS). A scan mustn't mark every file in it missing;
  - **when each file was added,** for a "recently added" view, recorded from the first scan, for the same reason as `added_at`;
  - **when each folder was last scanned.**
- **Search:** step 5.
- **A database on a network file system, or on FUSE without `--library-dir`:** refused, as for the state folder. SQLite's WAL mode doesn't work over a network.
- **Restoring a backup:** by hand, by copying it over `library.db` while no `ks-library` runs. A command for it can come later.
- **A log file:** `ks-library` writes to standard error only. The UI process, in Phase 3, logs through the supervisor like every other process.
- **Paths that aren't valid UTF-8** for music folders. Files inside them are step 4's to decide.

## Open questions

None. The maintainer approved these on 2026-12-06, with the spec:

1. **The writer's backup before a migration is required** (requirement 18): if it fails, the migration doesn't run. ADR 0004 §6 calls every failed backup a warning.
2. **A reader migrates an older database** through the writer's lock (requirement 9), rather than refusing to read until a write command has run.
3. **Adding a folder already in the library succeeds** (requirement 20), and prints that it's already there.
4. **The music-folder table's name,** `music_folders`, which keeps it apart from the library folder.
5. **The edit to ADR 0004 §6** (requirement 31).
