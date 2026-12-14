# Feature: The scanner (step 4)

- **Status:** Approved by the maintainer on 2026-12-12. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 4 (ADR 0004 §11)
- **Built by:** loop, after this spec and its acceptance tests are written interactively

## Goal

Fill the library. `ks-library scan` walks the music folders, skips each file whose status hasn't changed without opening it, asks the supervisor's workers to read the rest, and stores what they find: a file for each path, with its tags, and a track for each audio hash. A moved or renamed file keeps its row. A file that has gone is marked missing, not deleted. A file that a worker refuses or crashes on is flagged, and isn't asked for again until it changes. A drive that's unplugged leaves its files as they were. The scan carries on past all of these.

## Context

- **ADRs that apply:**
  - **ADR 0004 §4:** a track is its audio. Files and tracks are separate: a file is a path, its tags, and its status; a track is an audio hash. Tags belong to the file, and analysis (step 6) to the track. The fast path skips an unchanged file without opening it. A file that has gone is marked missing, and a new file whose hash matches a missing file's track takes its place.
  - **ADR 0004 §5:** `ks-library scan` rescans the music folders incrementally, and writes in batches, each a transaction. There are no live notifications in Phase 2. Music files are opened read-only, and only workers parse them.
  - **ADR 0004 §2:** a job answered `Refused` flags its file, and the file isn't tried again until its status changes. `Unavailable` says nothing about the file.
  - **ADR 0004 §6:** hand-written SQL, numbered migrations, WAL with `synchronous=FULL`.
  - **ADR 0002 §6:** the music is never modified.
- **What exists:**
  - **The library core** (`specs/library-core/spec.md`): `ks::library`, with `open_writer()`, `open_reader()`, the writer's lock, backups, migrations, and schema version 1, which holds only `music_folders`. `ks-library folder add|remove|list`.
  - **Library jobs** (`specs/library-jobs/spec.md`): `ks::client::Session::start_read()` and `next_read()`, which keep up to `kMaxClientLibraryJobs` (16) reads going; the answers `FileRead`, `Error` `Refused`, `Error` `Unavailable`, and `Error` `NotSupported`; and `ks-library read`, which reads files without touching the database, and is the model for asking, waiting, and noticing that `kool_spin` has stopped answering.
  - **The read job** (`specs/read-job/spec.md`): what a `FileRead` holds: the hash in two 64-bit halves, `hash_version`, the rate, channels, frames, codec, and the 14 tags, which `decode()` has already checked (UTF-8, no NUL, within their limits).
  - **The hash on real music** (`specs/hash-check/spec.md`): no retag of the maintainer's library changed a hash, so step 4 stores `kAudioHashVersion` 2.
- **The maintainer's design choices** (2026-12-12):
  - the fast path compares a file's size, modification time, and status-change time (`ctime`), all in nanoseconds, and not its device and inode, which amends ADR 0004 §4 (requirement 33). Removable drives get new device numbers when they're mounted again, and on Linux, FAT and exFAT drives, which DJs' USB sticks often use, get new inode numbers at every mount, so the ADR's fields would have every rescan of such a drive read every file again. The status-change time also catches a retag by a tagger that keeps the modification time (Mp3tag and Kid3 can), which the modification time alone misses;
  - a file whose name isn't valid UTF-8, or has a control character, is skipped and reported, so paths stay text, as music folders' are;
  - what counts as music is decided by the file's extension, and hidden files and folders are skipped;
  - removing a music folder drops its files' rows from the database, but keeps their tracks;
  - a music folder that is offline (gone, or empty where the library has files) is skipped, and its files keep their state;
  - `ks-library scan` connects to `kool_spin` only when a file needs reading, so a rescan with nothing to read needs no supervisor;
  - a file answered `Unavailable` is asked for again after 1 s, and after 5 s more, and then left for the next scan.
- **This changes library-core's acceptance tests:** they assume that the program's schema is version 1, and number their own test migrations from 2. With schema version 2, they count from `kSchemaVersion` instead. That change is made with this spec's acceptance tests, interactively, since they're protected; what they check doesn't change.
- **The API exists before the code:** the acceptance tests compile against the public headers, whose bodies are stubs until the loop builds them, so every acceptance test fails until then.
- **Terms:**
  - a *music folder* is a folder the user added to the library (`specs/library-core/spec.md`);
  - a *music file* is a file that counts as music (requirement 6);
  - a file's *status* is its size, modification time, and status-change time (requirement 9);
  - a *file* in the database is a row of `files`, and a *track* a row of `tracks`.

## Requirements

### Schema version 2

1. **`kSchemaVersion` is 2.** Migration 2, a migration of its own as `specs/library-core/spec.md` requirement 12 says, adds:

    ```sql
    ALTER TABLE music_folders ADD COLUMN scanned_at INTEGER;

    CREATE TABLE tracks (
        id           INTEGER PRIMARY KEY,
        hash         BLOB NOT NULL CHECK (length(hash) = 16),
        hash_version INTEGER NOT NULL CHECK (hash_version > 0),
        codec        TEXT NOT NULL,
        sample_rate  INTEGER NOT NULL,
        channels     INTEGER NOT NULL,
        frames       INTEGER NOT NULL,
        UNIQUE (hash_version, hash)
    ) STRICT;

    CREATE TABLE files (
        id            INTEGER PRIMARY KEY,
        folder_id     INTEGER NOT NULL REFERENCES music_folders (id) ON DELETE CASCADE,
        path          TEXT NOT NULL,
        size          INTEGER NOT NULL,
        mtime_ns      INTEGER NOT NULL,
        ctime_ns      INTEGER NOT NULL,
        added_at      INTEGER NOT NULL,
        missing_since INTEGER,
        track_id      INTEGER REFERENCES tracks (id),
        refused       TEXT,
        title         TEXT NOT NULL,
        artist        TEXT NOT NULL,
        album         TEXT NOT NULL,
        album_artist  TEXT NOT NULL,
        genre         TEXT NOT NULL,
        comment       TEXT NOT NULL,
        composer      TEXT NOT NULL,
        remixer       TEXT NOT NULL,
        label         TEXT NOT NULL,
        grouping      TEXT NOT NULL,
        year          TEXT NOT NULL,
        track_number  TEXT NOT NULL,
        bpm           TEXT NOT NULL,
        initial_key   TEXT NOT NULL,
        UNIQUE (folder_id, path),
        CHECK ((track_id IS NULL) = (refused IS NOT NULL))
    ) STRICT;

    CREATE INDEX files_by_track ON files (track_id);
    ```

    Version 1 databases are migrated as `specs/library-core/spec.md` says, backed up first, and keep their music folders, with `scanned_at` empty.
2. **A track** is one audio hash: `hash` is the 16 bytes of the `FileRead`'s hash, `hash_high` then `hash_low`, each big-endian, so that its hexadecimal form is what `ks-library read` prints. `hash_version`, `codec`, `sample_rate`, `channels`, and `frames` are the `FileRead`'s. A track's row is written once, by the first file read with its hash and version; another file with the same audio links to it and changes nothing in it.
3. **A file** is one path in a music folder:
    - `path` is relative to its music folder, with `/` between its components, and no `.`, `..`, or empty component;
    - `size`, `mtime_ns`, and `ctime_ns` are its status (requirement 9) when it was last read;
    - `added_at` is when a scan first found it: the start of that scan, in whole seconds since the Unix epoch (UTC), from the writer's clock. A file that moves keeps it (requirement 17);
    - `missing_since` is empty while the file is present, and otherwise the start of the scan that found it gone;
    - a file that was read has its track in `track_id`, and its 14 tags, in `TagField`'s order, each as the `FileRead` gives it; `initial_key` is `TagField::Key`;
    - a file that was refused has `refused`, the `Error`'s text, no track, and every tag empty.

    So every file has a track or a refusal, never both and never neither: the `CHECK` enforces it.
4. **Tracks outlive their files.** A file that's read again and has other audio, or that's refused, or whose music folder is removed, leaves its old track in place, even with no file left, so that its analysis and cue points (step 6, and later) come back if the audio does. Removing tracks that have no files is a later command's job.
5. **Removing a music folder** (`ks-library folder remove`) drops the rows of its files, through `ON DELETE CASCADE`, in the same transaction. Its output doesn't change.

### Which files count

6. **A music file** is an entry inside a music folder, at any depth:
    - whose name ends, in any case, in `.mp3`, `.flac`, `.ogg`, `.oga`, `.opus`, `.m4a`, `.mp4`, `.wav`, `.aif`, `.aiff`, or `.aifc`, with something before the dot;
    - that is a regular file, or a symbolic link to one;
    - with no component of its path, from the music folder down, that starts with `.`. This leaves out the `._` files that macOS writes beside each file on a FAT drive, and folders such as `.Trashes`.

    Symbolic links to folders aren't followed, so the walk can't loop, or reach a file twice through two paths. A symbolic link to a file is a file at the link's path, with the status of what it points to. A dangling link, and anything else (a folder named `x.mp3`, a FIFO, a socket, a device), is ignored. The walk crosses into other file systems mounted inside a music folder.
7. **Skipped names:** a music file whose path relative to its music folder isn't valid UTF-8, or has a control character (U+0000 to U+001F, or U+007F), or whose full path is longer than the system can open in one call, is skipped: it isn't read or stored. That limit is `PATH_MAX` less one, for the terminating NUL that `PATH_MAX` counts: 4,095 bytes on Linux, and 1,023 on macOS. A longer path would be found by the walk, which goes through descriptors, but couldn't be opened to be read (requirement 15), nor loaded on a deck, so it would be unavailable at every scan. Both limits are within `kMaxPathSize` (4,096 bytes, the longest a deck load can carry). Each skipped name has a warning (requirement 26), and is counted. On macOS, file names are always UTF-8. (The limit was the maintainer's change, 2026-12-13, after approval: it was `kMaxPathSize`.)
8. **Never written:** the scan opens music files read-only, and only to pass them to a worker. It opens no other file in a music folder, and writes nothing to the music folders.

### The walk and the fast path

9. **A file's status** is its size, its modification time, and its status-change time, each time in nanoseconds since the Unix epoch, as `stat()` gives them (`st_mtim` and `st_ctim` on Linux, `st_mtimespec` and `st_ctimespec` on macOS). Two statuses are equal when all three are.
10. **A scan has two phases.** First it walks each music folder in turn and works out what needs reading; then it reads those files. So a file that moved from one music folder to another is already missing when its new path is read (requirement 17).
11. **Walking a folder:** the scan lists the music folder and its subfolders, and takes the status of each music file it finds. Then, for each music file found:
    - **no row at its path:** it needs reading;
    - **a row whose status is equal:** it's *unchanged*, and isn't opened. That holds for a file that was refused, too: it isn't asked for again;
    - **a row whose status differs:** it needs reading.

    With `--full`, every music file found needs reading, whatever its status.
12. **Gone:** a file's row whose path wasn't found, in a music folder that isn't offline (requirement 19), and not under a folder that couldn't be listed (requirement 21), and whose file wasn't already missing, is marked missing: `missing_since` is the scan's start. Its tags, track, and refusal stay as they were.
13. **Back again:** a missing file found again at its path is present again: `missing_since` is cleared. If its status is equal, it's unchanged; otherwise it needs reading, and stays missing until it's read.
14. **The walk's transaction:** each folder's walk ends with one transaction that marks its gone files missing and clears `missing_since` for those that came back unchanged. Nothing is written for a folder that's offline (requirement 19).

### Reading

15. **Asking for a file:** the files that need reading are asked for in the order of their music folders' paths, then of their own paths, by bytes. Each is opened when its turn comes, read-only, with `O_NONBLOCK` and `O_NOCTTY`, as `ks-library read` opens files, and its status is taken from the descriptor (`fstat()`), not from the walk. That's the status stored with its answer, so a file that changes after it was opened is read again by the next scan. It's sent with `start_read()`, with at most `kMaxClientLibraryJobs` waiting at once. A file that can't be opened, or isn't a regular file any more, is *unavailable* (requirement 20), and its row doesn't change.
16. **The answers:**
    - **`FileRead`, for a path with no row:** the file is *moved* if it takes a missing file's place (requirement 17), and otherwise *new*: a row is added, with `added_at` the scan's start, its tags, and its track: the track whose `hash` and `hash_version` it has, which is added if there's none.
    - **`FileRead`, for a path with a row:** the file is *changed*. Its row gets the new status, tags, and track, and loses any refusal. It keeps its `id` and `added_at`, and stops being missing.
    - **`Error` `Refused`:** the file is *refused*, and flagged: its row, added (with `added_at` the scan's start) or updated (keeping its `id` and `added_at`, and no longer missing), gets the status, `refused`, no track, and empty tags. It has a warning (requirement 26). It isn't asked for again until its status changes, or a `--full` scan.
    - **`Error` `Unavailable`:** requirement 20.
    - **`Error` `NotSupported`:** `kool_spin` is stopping. Nothing more is asked for, and this file, every file still waiting, and every file not yet asked for, are unavailable, without asking again.
17. **Moves:** a new file's audio may be a missing file's. When a `FileRead` comes for a path with no row, and its track has a missing file, in any music folder, the missing file takes the new path: its row gets the new music folder, path, status, and tags, and stops being missing, and keeps its `id`, `added_at`, and track. If the track has several missing files, the one whose file name (the last component) is the same is chosen, then the one missing longest, then the lowest `id`. A new file whose track has no missing file is a new row, even if the track has present files: it's a copy.
18. **Batches:** the answers are written in transactions, each of at most 500 files, and one is committed at least every 2 s while answers come in, and when the last is in. An answer is in the database by the time its batch commits, and the scan's work survives a kill up to its last commit (requirement 24).

### Offline, unreadable, and unavailable

19. **An offline folder** has its files left as they were: none is marked missing, read, or changed. A music folder is offline when:
    - it can't be opened as a folder (it doesn't exist, as when its drive isn't mounted; it isn't a folder; or opening it fails), with the error's text; or
    - it's walked whole, and holds no music files, not even skipped ones, while the library has files in it that aren't missing. That's an empty mount point, or a folder whose drive is mounted elsewhere. The error says how many files the library has there, and that removing the folder and adding it again is the way to empty it.

    It has an error line (requirement 26), and the scan goes on to the next folder.
20. **Unavailable:** a file whose answer is `Error` `Unavailable` is asked for again 1 s after that answer, and again 5 s after the second. If the third answer is `Unavailable` too, the file is left: nothing about it is written, so a new file has no row, and a changed one keeps its old row and status, and the next scan reads it. Unavailable files are never flagged. Each has an error line (requirement 26).
21. **A folder inside a music folder that can't be listed** (permission denied, an I/O error) has an error line, and the files under it are neither found nor gone: their rows stay as they were, and the folder isn't walked whole. A music file whose status can't be taken is the same: its row, if it has one, stays as it was. A music file that disappears between the listing and its status (`ENOENT`) is gone.
22. **`scanned_at`:** a music folder's `scanned_at` is set to the scan's start, in the scan's last transaction, when the scan walked it whole, and every music file in it that needed reading was read or refused. Otherwise it keeps its old value.

### `kool_spin`

23. **Connecting when needed:** the scan connects to `kool_spin` (as `ks-library`, through `--runtime-dir`'s socket, with `ks-library read`'s default) only when the first file needs reading. A scan that reads nothing never connects, and doesn't need `kool_spin` running.

    - **If it can't connect,** it says so in one error line, and every file that needed reading is unavailable, without asking again. The walks' transactions are still written.
    - **If the connection is lost,** or `kool_spin` stops answering (as `ks-library read` decides it: no answer for 10 s, then no `Pong` within 5 s), it says so in one error line, and every file still waiting or not yet asked for is unavailable. What was answered before is written.

### Killed at any moment

24. **Consistency:** every change is a transaction, so a scan killed at any moment, by a signal or a power cut that its storage survives, leaves each walk's transaction and each batch all there or not at all. The next scan carries on from it: the files already written are unchanged, and are skipped. `kool_spin` drops the jobs of a client that has gone (`specs/library-jobs/spec.md` requirement 4). `ks-library` installs no signal handlers (`specs/library-core/spec.md` requirement 27).

### `ks-library scan`

25. **`ks-library [--library-dir <path>] [--runtime-dir <dir>] scan [--full] [<folder>...]`** is a writer: it holds the writer's lock for the whole scan. With no folder named, it scans every music folder. A folder named is found as `folder remove` finds one (`specs/library-core/spec.md` requirement 21); naming one that isn't in the library fails with status 1, before anything is scanned, and naming one twice scans it once. `--runtime-dir` is allowed with `read` and `scan`, and `--library-dir` with every command but `read`. `--full` twice, or with any command but `scan`, is a usage error. `--help` shows the new command.
26. **Output:**
    - **Standard output**, once the scan is over: one line for each music folder that wasn't offline, in the order of their paths:

      ```
      /music: 10000 found, 12 new, 1 moved, 3 changed, 9981 unchanged, 1 refused, 2 unavailable, 2 missing, 1 skipped
      ```

      Each music file found is exactly one of new, moved, changed, unchanged, refused, and unavailable, so those add up to `found`. `missing` counts the files that this scan marked missing (requirement 12), except those that moved to another path in the same music folder, and `skipped` the names that requirement 7 skips, which aren't in `found`. A file moved within a music folder is only `moved` there; one that came from another music folder is `moved` in its new folder and `missing` in its old one. (The maintainer's choice, 2026-12-12, after approval.)
    - **Standard error**, one line each, as they happen, each starting `ks-library: `:
      - errors: `<folder>: offline: <why>`; `<folder>: can't list: <why>` (requirement 21); `<path>: unavailable: <why>`; and `kool_spin`'s connection failing or being lost;
      - warnings, starting `ks-library: warning: `: `<path>: refused: <why>`; `<path>: skipped: <why>`;
      - while files are being read, every 10 s: `ks-library: read <n> of <m> files`.

      Paths are full paths, with control characters and bytes that aren't UTF-8 printed as `\xNN`, so that each is one line.
27. **Exit status:** 0 when every music folder scanned was walked whole and every file that needed reading was read or refused; 1 otherwise (an offline folder, a folder that couldn't be listed, an unavailable file, `kool_spin` unreachable or lost), and for the failures of `specs/library-core/spec.md` (the lock, the database); 2 for a usage error. A refused or skipped file doesn't make it 1: it's the file's fault, and it's been dealt with. A library with no music folders scans nothing, prints nothing, and exits 0.

### The API

28. **`<ks/library/scan.h>`** holds, at least:
    - **a reader:** an abstract class with `start_read(int file)` and `next_read(timeout)`, shaped as `ks::client::Session`'s, so that the scan doesn't depend on `ks::client`. `ks-library` gives it one that wraps a `Session`; tests give it their own;
    - **`scan(database, options, connect)`**, where `options` hold the folders to scan (all, if empty), `--full`, the scan's start time, the two waits before asking again (1 s and 5 s in `ks-library`), and the batch limits (500 files and 2 s in `ks-library`), and `connect` is called once, when the first file needs reading, and returns a reader or why there isn't one;
    - **its report:** for each music folder, whether it was offline, and its counts; every line of requirement 26 for standard error, in order, also given to a callback as it happens; and whether the scan was whole (requirement 27).

    **`<ks/library/files.h>`** holds a way to list every file and track, with every column, for tests and later commands. The acceptance tests fix these headers' names and the declarations they use; the build may add to them.
29. **Errors are values:** as in `specs/library-core/spec.md` requirement 29. A database error during a scan ends it, with status 1; what was committed stays.
30. **`ks::library` still doesn't link** FFmpeg, TagLib, the engine, or `ks::client` (`specs/library-core/spec.md` requirement 1). It uses `ks::ipc`'s `FileRead` and `Error`.

### Fuzzing

31. **`ks_library_args_fuzz`** reaches `scan` and its options, and still runs clean under the `fuzz` preset.

### The documents

32. **Done interactively,** since a loop can't edit protected files: ADR 0004, with this spec, as requirement 33 says; and `CLAUDE.md`'s status, which records step 4, once it's built.
33. **ADR 0004** changes with this step:
    - **§4, the fast path:** the scan compares size, modification time, and status-change time, in nanoseconds, not device and inode (the maintainer's reasons are in **Context**). A file whose status changed, and a new file, are read by a worker; `--full` reads every file.
    - **§4, moves:** a file's tags travel with it; a missing file whose audio turns up at a new path, in any music folder, takes that path, keeping its row.
    - **§5:** what counts as music (requirement 6); skipped names (requirement 7); offline folders (requirement 19); `ks-library scan` needs `kool_spin` only when a file needs reading.
    - **§6:** removing a music folder drops its files' rows, and keeps their tracks.

## Acceptance criteria

The tests are in `tests/acceptance/scanner/`. Each uses library and music folders of its own, in a temporary directory, never the user's.

**The fake reader:** most tests run `scan()` in the test's own process, with a reader the tests provide instead of `kool_spin`. What it answers comes from the file it's given, a text file named as music: a hash, tags, a refusal, or `Unavailable` a given number of times before it answers; or to wait until the test lets it go. A file that isn't a script is refused. It counts what it's asked for. These tests don't start `kool_spin`, so they run in the build loop's sandbox.

**Timing:** following `docs/process.md`'s two tiers, the `[auto]` tests count what the scan does (what it opens, and what it asks for), and their deadlines only catch a hang. How long a rescan takes is a `[hardware]` criterion, measured on the reference machines.

**Through `kool_spin`:** the tests that start `kool_spin` follow `specs/library-jobs/spec.md`'s rules, with `ks_fake_library_worker` where a test needs a worker to crash. The build loop's sandbox blocks them (`CLAUDE.md`); the maintainer runs them.

The schema (`schema_test.cpp`):

- [ ] `[auto]` **Version 2:** a new library is at version 2, with the tables, columns, and index of requirement 1. A version 1 library with two music folders, written by the step 2 schema, is migrated, after a backup, and keeps its folders and their `added_at`, with `scanned_at` empty. Inserting a file with both a track and a refusal, or neither, fails. (test: "Scanner: schema version 2")
- [ ] `[auto]` **Removing a folder:** after a scan, `folder remove` drops that folder's files, and only its; their tracks stay. Adding the folder again and scanning it gives its files new rows, linked to the same tracks, by `id`. (test: "Scanner: removing a music folder")

What counts (`walk_test.cpp`):

- [ ] `[auto]` **Music files:** each extension of requirement 6, in lower and upper case, is found; `x.txt`, `.mp3`, `x.mp3.part`, a folder named `x.mp3`, and a FIFO named `y.mp3` aren't; `._x.mp3`, `.hidden/x.mp3`, and `.Trashes/x.mp3` aren't. A symbolic link to a music file is found at the link's path; a symbolic link to a folder of music files, and one in a loop, aren't followed; a dangling link isn't found. Nothing in the music folders changes: every file's bytes, and every file's and folder's modification time, are as they were. (test: "Scanner: which files count")
- [ ] `[auto]` **Skipped names:** on Linux, a file whose name isn't valid UTF-8, and on both, one whose name has a newline, and one whose full path is one byte longer than the limit of requirement 7 (4,095 bytes on Linux, 1,023 on macOS), are skipped: no row, a warning each with `skipped: `, counted in `skipped`, and status 0. A file beside it whose full path is exactly the limit is found, read, and stored. (test: "Scanner: names that are skipped")

Scanning (`scan_test.cpp`), with the fake reader:

- [ ] `[auto]` **A first scan:** a folder with files in subfolders gets a row for each, with its relative path, its status as `stat()` gives it, its tags, `added_at` the scan's start, and its track's hash, version, codec, rate, channels, and frames as the reader gave them; two files with the same audio share a track. The counts are all `new`; `scanned_at` is the scan's start. (test: "Scanner: a first scan")
- [ ] `[auto]` **The fast path:** a second scan asks for nothing, and counts every file `unchanged`. A file whose modification time changes, one whose contents change and whose modification time is then set back (so only its `ctime` differs), and one that is replaced by another of the same size and times through a rename, are each asked for, and counted `changed`. `--full` asks for every file. (test: "Scanner: the fast path")
- [ ] `[auto]` **Changed files:** a file that's read again with new tags and the same audio keeps its `id`, `added_at`, and track, and has the new tags; one read again with other audio links to a new track, and the old track stays. (test: "Scanner: changed files")
- [ ] `[auto]` **Missing and back:** a deleted file is marked missing, with `missing_since` the scan's start and its tags and track kept, and counted `missing` once: a later scan doesn't count it again. Put back with the same status, it's present again, unchanged and not asked for, with the same `id`. (test: "Scanner: missing files")
- [ ] `[auto]` **Moves:** a file renamed in its folder, one moved to a subfolder, and one moved to another music folder keep their `id`, `added_at`, and track, have their new paths and tags, and count `moved`; the one moved to another music folder also counts `missing` in the folder it left, and the two moved within their folder don't. With two missing files of the track, the one with the same file name takes the new path. A copy of a present file is a new row of the same track. (test: "Scanner: moved files")
- [ ] `[auto]` **Refused files:** a refused new file has a row with `refused`, the refusal's text, no track, and empty tags; it has a warning with `refused: `, counts `refused`, and the exit status is 0. A later scan doesn't ask for it, and counts it `unchanged`. Once its contents change, it's asked for again, and when it's read, its refusal is gone. A file that was read, and is refused once it changes, loses its track and tags; the track stays. (test: "Scanner: refused files are flagged")
- [ ] `[auto]` **Unavailable files:** a file that's `Unavailable` once is asked again, no sooner than the first wait, and stored. One that's `Unavailable` three times isn't stored, has an error line with `unavailable: `, counts `unavailable`, and makes the scan not whole; a changed file that stays unavailable keeps its old row and status. The next scan reads them. A `NotSupported` answer makes every file not yet answered unavailable, without asking again. (test: "Scanner: unavailable files")
- [ ] `[auto]` **Offline folders:** with two music folders, one deleted, the other is scanned, and the deleted one's files are unchanged, none missing, with an error line with `offline: `; so is an empty folder whose library files aren't missing. An empty folder with no files in the library is scanned, with 0 found. A subfolder that can't be listed (mode 000, as a user other than root) has an error line with `can't list: `, and its files are unchanged, while its siblings are scanned. `scanned_at` is set only for folders scanned whole. (test: "Scanner: offline folders")
- [ ] `[auto]` **Batches:** while the reader holds its 1,201st answer, a separate read-only connection sees at least 1,000 files of the scan. With the batches' time limit set to 100 ms, while the reader holds an answer, the files answered before it become visible, within a 10 s deadline. (test: "Scanner: written in batches")
- [ ] `[auto]` **Not connecting:** a scan that needs no reading never calls `connect`. One that can't connect has every file that needed reading unavailable, without asking again, still marks gone files missing, and isn't whole. (test: "Scanner: connecting only when needed")

Killed and timed (`killed_test.cpp`), with a helper program the tests build, which scans through `ks::library` with the fake reader and prints each batch it commits:

- [ ] `[auto]` **Killed mid-scan:** a first scan of 2,000 files, killed with `SIGKILL` 20 times at random moments in its reading: each time, `PRAGMA integrity_check` says `ok`, every file has a track or a refusal, every batch the helper reported is there, and the next scan, unkilled, ends whole with each of the 2,000 files once. (test: "Scanner: killed mid-scan")
- [ ] `[auto]` **A rescan of 10,000 unchanged files reads none:** with 10,000 files in 100 folders, each made unreadable (mode 000, as a user other than root), so that opening any of them would fail, and the library's rows for them written by the helper directly, with each file's status after that (`chmod` changes `ctime`), `ks-library scan`, with no `kool_spin` running, prints `10000 found, 0 new, 0 moved, 0 changed, 10000 unchanged, 0 refused, 0 unavailable, 0 missing, 0 skipped`, and exits with status 0, within a 60 s deadline that only catches a hang. (test: "Scanner: a rescan of 10,000 unchanged files")
- [x] `[hardware]` **A rescan of 10,000 unchanged files takes seconds:** 10,000 readable files in 100 folders, first scanned by the helper with the fake reader, then rescanned by `ks-library scan` in a `release` build, from a warm cache, takes under 2 s, on the Linux desktop and the MacBook. (test: "Scanner: timing a rescan of 10,000 unchanged files") Measured at 157fa6f on 2026-12-13: 0.029 s on the Linux desktop (`docs/hardware/linux-desktop.md`) and 0.025 s on the MacBook Air (`docs/hardware/macbook-air.md`).

`ks-library scan` with `kool_spin` (`ks_library_scan_test.cpp`):

- [ ] `[auto]` **Real files:** the tagged fixtures of `specs/read-job/spec.md`, with the real worker: each file's row holds the tags and track that `ks-library read` prints for it, its `hash` in hexadecimal is the `hash:` line, standard output is exactly the line of requirement 26, and the status is 0. A second scan starts no worker. (test: "ks-library scan: real files")
- [ ] `[auto]` **A worker that crashes:** with `ks_fake_library_worker`, five files, one of which crashes its worker after its `Pong`: the other four are stored, the fifth is flagged with a refusal naming signal 11 and has a warning, and the status is 0. A second scan starts no worker for it (its marker doesn't appear). Once it's rewritten to be read, a third scan reads it and clears the flag. (test: "ks-library scan: a worker crash flags its file")
- [ ] `[auto]` **`kool_spin` lost:** with no `kool_spin`, a scan with new files exits with status 1, with one line saying it can't reach `kool_spin`, and stores none of them; a deleted file is still marked missing. With `kool_spin` killed while a job is held, the scan exits with status 1, and what was answered before is stored. (test: "ks-library scan: without kool_spin")

The command line (`cli_test.cpp`):

- [ ] `[auto]` **Usage:** each of these exits with status 2, a line starting `ks-library: `, nothing on standard output, and no library folder created: `scan --full --full`; `folder list --full`; `read --full <file>`; `--runtime-dir` with `folder list`; an empty folder path. `scan` naming a folder not in the library exits with status 1 and scans nothing. `--help` mentions `scan`. (test: "ks-library scan: usage")
- [ ] `[auto]` **Fuzzed:** `ks_library_args_fuzz` reaches `scan`, and still runs clean under the `fuzz` preset. (fuzz target: `ks_library_args_fuzz`)

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged, except library-core's, which count schema versions from `kSchemaVersion` instead of 1 (see **Context**).
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [x] `[manual]` **Real music,** on Linux and macOS: a first scan of the maintainer's library reads every file, with no `refused` that the file doesn't deserve; a rescan reads nothing, and takes seconds. Then, after retagging a few files (one with the tagger keeping the modification time), renaming and moving a few, and deleting one, a rescan counts them `changed`, `moved`, and `missing`, and their rows say so. Test was performed on 2026-12-13 and passed on the MacBook AIR and Linux laptop. 3,079 files.
- [x] `[manual]` **A drive that comes and goes:** a music folder on a USB drive, scanned; the drive unplugged, and a scan says the folder is offline and leaves its files; plugged back in, mounted again, and a scan reads nothing. Test was performed on 2026-12-13 and passed on the MacBook AIR and Linux laptop.
- [x] `[manual]` **While playing,** on the Inpulse 500: a first scan of several hundred files while a deck plays causes no audible fault, and `late_blocks` in `ks-play status` doesn't rise. Test was performed on 2026-12-13 and passed on the MacBook AIR and Linux laptop. No late_blocks and no audible faults.

## Out of scope

- **Search:** step 5. The FTS5 index over files' tags and names comes with it, and with a migration of its own.
- **Analysis:** step 6, and the flags for analysis jobs.
- **Listing files from the command line,** such as the missing or refused ones: a later command. The tests read the database through `<ks/library/files.h>`.
- **A music folder that comes back at another path** (`/Volumes/Music 1` on macOS): a later `folder move` command, which changes one row, since files' paths are relative.
- **Watching folders for changes:** Phase 3 (ADR 0004 §5).
- **Parsing** `year`, `track_number`, `bpm`, and `key` into numbers: their text is stored as the file has it.
- **Pruning tracks** that have no files left (requirement 4).
- **Unicode normalization of paths:** a name is stored as the file system gives it. Two names that differ only in normalization are two files.
- **A new `kAudioHashVersion`:** none is planned. When one comes, it decides how tracks are identified again; until then, `--full` reads every file again, and a file whose new hash differs links to a new track.
- **Changing the session journal,** which still records paths (ADR 0004 §4).

## Open questions

None. The maintainer approved these on 2026-12-12, with the spec:

1. **The batch limits** (requirement 18): 500 files and 2 s. A kill loses at most that much work, and a reader sees progress that often.
2. **The rescan's time limit** (criterion "A rescan of 10,000 unchanged files takes seconds"): 2 s, on the reference machines, in the hardware tier (`docs/process.md`, "Timing: CI and the hardware tier"). CI checks instead that the rescan opens no file. On an SSD, it should take well under a second, so 2 s leaves room for a slower disk without hiding a regression that reads every file.
3. **Refused and skipped files don't fail the scan** (requirement 27): they're the files' fault, they're reported as warnings, and status 1 is kept for what the user should look into now: an offline folder, a drive that failed, or `kool_spin`.
4. **A refused file loses its tags and track** (requirement 3), so its row describes the file as it is now, not as it was.
5. **Moves match only missing files** (requirement 17), in any music folder; a file in an offline folder isn't missing, so its audio turning up elsewhere is a copy.
6. **A progress line every 10 s** on standard error (requirement 26), since a first scan of a large library takes minutes.
