# Feature: Storing the analysis (step 6b)

- **Status:** Approved by the maintainer on 2026-12-16. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 6b (ADR 0004 §11, step 6)
- **Built by:** loop, after this spec and its acceptance tests are written interactively

## Goal

Analyze the library, and keep what's found. `ks-library analyze` picks the tracks that need analyzing: those never analyzed, those analyzed by another version of an analyzer, and those whose cache file is missing. It asks the supervisor's workers to analyze one file of each, and stores the results: the grid as found and the loudness in the database, and the beats and the waveform in a cache file for each track, outside the database. A track that a worker refuses or crashes on is flagged, and isn't asked for again until an analyzer's version changes. Like the scan, it carries on past failures, writes in batches, and is safe to kill at any moment.

## Context

- **ADRs that apply:**
  - **ADR 0004 §2:** an analysis job reports the audio hash of what it analyzed, so that its result is stored against the audio that was analyzed. A job answered `Refused` is flagged, with the analyzer's version, and isn't tried again until that version changes. `Unavailable` says nothing about the file.
  - **ADR 0004 §4:** analysis belongs to the track (one audio hash), not to the file: two copies of the same audio share one analysis.
  - **ADR 0004 §6:** the database holds tracks and their analysis. Waveform summaries live outside it, in a cache folder (`$XDG_CACHE_HOME/kool_spin/`, or `~/Library/Caches/kool_spin/`), one file per audio hash, written atomically; they can be made again, so the system may clear the cache, and a missing summary means analyzing the track again.
  - **ADR 0004 §8:** the beats are kept, so that variable grids can come later without analyzing again. The grid is stored as found, and folded when it's shown. Each analyzer's version is stored with its result. Tracks are analyzed again by `ks-library analyze`, never by a scan.
  - **ADR 0002 §6:** the music is never modified.
- **What exists:**
  - **The scanner** (`specs/scanner/spec.md`): schema version 2's `files` and `tracks`, `scan()` and its `Reader` and `Connect`, which this step mirrors; its batches, retries, progress line, output, and exit statuses, which this step follows.
  - **Search** (`specs/search/spec.md`): schema version 3.
  - **The analysis job** (`specs/analysis-job/spec.md`): `ks::client::Session::start_analysis()` and `next_analysis()`, whose answers carry a `msg::Analysis` and the analysis segment; `ks::client::read_analysis()`, which copies and checks what a worker wrote, and returns an `analysis::Analysis`; `ks::analysis_results` (`<ks/analysis/results.h>`, `grid.h`, `versions.h`), which has no dependencies; `ks-library analyze-file`, which prints an analysis without touching the database; and `ks_fake_analysis_worker`.
- **The maintainer's design choices** (2026-12-16):
  - the beats go in the cache file, beside the waveform, not in `library.db`: as 64-bit frames, a library of 100,000 tracks would hold about 600 MB of beats, copied into each of five backups. The database keeps the grid, the loudness, and the versions. This amends ADR 0004 §8, which has the beats "stored too", and §6 (requirement 35). Losing a cache file means analyzing its track again, for the beats as for the waveform;
  - `ks-library analyze` analyzes the tracks that need it (requirement 11): never analyzed, analyzed by another version of an analyzer, or whose cache file is missing or doesn't match; a refused track is skipped until an analyzer's version changes. `--all` analyzes every track again. Music folders named narrow it, as they narrow a scan;
  - step 6b is built by a loop, after its spec and acceptance tests are written interactively, with stubs, as the scanner was.
- **This changes search's acceptance tests:** "Search: schema version 3" checks that `kSchemaVersion` is 3. With schema version 4, it checks that it's at least 3, and that a new library is at `kSchemaVersion`. That change, and a seed for `analyze` in `ks_library_args_fuzz`, are made with this spec's acceptance tests, interactively, since they're protected; what they check doesn't change.
- **The API exists before the code:** the acceptance tests compile against the public headers, whose bodies are stubs until the loop builds them, so every acceptance test fails until then.
- **Terms:**
  - a *present file* is a row of `files` that has a track and isn't missing;
  - a track's *candidates* are its present files in the music folders that the run covers (requirement 10), in the order of their music folders' paths, then their own paths, by bytes;
  - the *run's versions* are the three analyzer versions that the run stores (requirement 30): in `ks-library`, `kBeatsVersion`, `kLoudnessVersion`, and `kWaveformVersion`;
  - a track's *cache file* is the file of requirement 6.

## Requirements

### Schema version 4

1. **`kSchemaVersion` is 4.** Migration 4, a migration of its own as `specs/library-core/spec.md` requirement 12 says, adds:

    ```sql
    CREATE TABLE analyses (
        track_id         INTEGER PRIMARY KEY REFERENCES tracks (id) ON DELETE CASCADE,
        beats_version    INTEGER NOT NULL CHECK (beats_version > 0),
        loudness_version INTEGER NOT NULL CHECK (loudness_version > 0),
        waveform_version INTEGER NOT NULL CHECK (waveform_version > 0),
        analyzed_at      INTEGER NOT NULL,
        refused          TEXT,
        sample_rate      INTEGER,
        frames           INTEGER,
        bpm              REAL,
        first_beat       REAL,
        beats            INTEGER,
        integrated       REAL,
        loudness_range   REAL,
        true_peak        REAL,
        points           INTEGER,
        CHECK ((bpm IS NULL) = (first_beat IS NULL)),
        CHECK (CASE WHEN refused IS NULL
                    THEN sample_rate IS NOT NULL AND frames IS NOT NULL AND beats IS NOT NULL
                         AND loudness_range IS NOT NULL AND points IS NOT NULL
                    ELSE sample_rate IS NULL AND frames IS NULL AND bpm IS NULL AND beats IS NULL
                         AND integrated IS NULL AND loudness_range IS NULL AND true_peak IS NULL
                         AND points IS NULL
               END)
    ) STRICT;
    ```

    Version 3 databases are migrated as `specs/library-core/spec.md` says, backed up first, and keep everything, with no analyses.
2. **An analysis** is one row of `analyses`, for one track, written by the last run that analyzed it:
    - `beats_version`, `loudness_version`, and `waveform_version` are the run's versions (requirement 30);
    - `analyzed_at` is the run's start, in whole seconds since the Unix epoch (UTC), from the writer's clock;
    - **a result** has no `refused`, and the `msg::Analysis`'s values: `sample_rate`; `frames`, the frames decoded; `bpm` and `first_beat`, the grid as found, not folded, or both empty if there's no grid; `beats`, how many beats; `integrated`, empty if there's none; `loudness_range`; `true_peak`, empty if there's none; and `points`, how many waveform points. The beats and the points themselves are in its cache file (requirement 6);
    - **a refusal** has `refused`, the `Error`'s text, and every other column but the versions and `analyzed_at` empty.

    So a track has at most one analysis, a result or a refusal, never both: the `CHECK`s enforce it.
3. **Analyses outlive files,** as tracks do (`specs/scanner/spec.md` requirement 4): removing a music folder, or a file's going missing or getting other audio, leaves its track's analysis as it was.
4. **A scan never analyzes,** and never changes `analyses`.

### The cache

5. **The cache folder:** `--cache-dir <path>` if given, resolved against the working directory; otherwise `$XDG_CACHE_HOME/kool_spin`, or else `$HOME/.cache/kool_spin`, or else the same under the effective user's home directory in the user database, on Linux; `$HOME/Library/Caches/kool_spin`, or else the same under the account's home, on macOS. A value that isn't an absolute path counts as missing, as for the library folder (`specs/library-core/spec.md` requirement 3). The state folder's rules (`specs/state-folder/spec.md` requirements 3 and 4) apply to it, with `--cache-dir` in the place of `--state-dir`: it's created, with its missing parents, with mode 0700, and refused if it isn't a directory, isn't the effective user's, can be written by the group or others, or may be on a network file system. With no cache folder at all, or one that's refused, `analyze` fails with status 1 before anything else.
6. **A track's cache file** is `analysis/<hh>/<hash>-<hash_version>.ksan` in the cache folder, where `<hash>` is the track's 16-byte hash in lower-case hexadecimal (32 digits, as `ks-library read` prints it), `<hh>` its first two digits, and `<hash_version>` the track's in decimal. Its folders are created with mode 0700, and the file with mode 0600.
7. **Its layout,** every number little-endian, with no padding:

    | Offset | Size | Field |
    |---|---|---|
    | 0 | 4 | `KSAN`, the magic |
    | 4 | 4 | the layout's version, 1 |
    | 8 | 16 | the track's hash, as `tracks.hash` holds it |
    | 24 | 4 | `hash_version` |
    | 28 | 4 | `beats_version` |
    | 32 | 4 | `waveform_version` |
    | 36 | 4 | `sample_rate` |
    | 40 | 8 | `frames` |
    | 48 | 8 | `beats`: how many beats follow |
    | 56 | 8 | `points`: how many waveform points follow |
    | 64 | 4 | `frames_per_point` |
    | 68 | 4 | 0 |
    | 72 | 8 × `beats` | the beats, in frames |
    | then | 3 × `points` | the points: low, mid, and high, one byte each |

    Its size is exactly `72 + 8 × beats + 3 × points` bytes.
8. **Writing one:** the file is written to `<name>.tmp` beside it (created or truncated, with `O_NOFOLLOW`), flushed with `fsync()`, and renamed over `<name>`, so that a reader finds the old file or the new one whole, never a part. The folder isn't synced: a file lost to a power cut is found missing, or not matching, by the next run, and its track is analyzed again (requirement 11). A cache file is always written before the transaction that stores its result commits (requirement 18).
9. **Checking one:** a cache file *matches* an analysis that has a result when it's a regular file whose size is exactly what its header says, and whose header has the magic, layout version 1, the track's hash and `hash_version`, and the analysis's `beats_version`, `waveform_version`, `sample_rate`, `frames`, `beats`, and `points`, with `frames_per_point` equal to `sample_rate / 100`, rounded down. Checking reads only the header and the file's status. *Reading* one (`read_cache_file()`, requirement 31) also copies the beats and the points, and checks, as `read_analysis()` does, that the beats increase strictly and are each below `frames`. Neither trusts the file: a header field is read once, and every count is checked against the file's size before anything is read by it.

### Which tracks

10. **The run covers** every music folder, or the music folders named (requirement 24). A music folder that can't be opened as a folder (it doesn't exist, as when its drive isn't mounted; it isn't a folder; or opening it fails) is *offline*: it has an error line, `<folder>: offline: <why>`, and its files aren't candidates. A track with no candidates isn't counted, or analyzed.
11. **A track needs analyzing** when it has candidates, and:
    - it has no analysis; or
    - its analysis's `beats_version`, `loudness_version`, or `waveform_version` differs from the run's, whether it's a result or a refusal; or
    - its analysis is a result, and its cache file doesn't match it (requirement 9): it's missing, or it was written by another analysis.

    Otherwise it's *unchanged*: its result is current, with its cache file, or it was refused by these versions. With `--all`, every track with candidates needs analyzing. Working this out opens no music file and needs no worker.
12. **Which file:** the tracks that need analyzing are asked for in the order of their first candidates. For each, the run takes its candidates in order, and asks for the first that it can open (read-only, with `O_NONBLOCK` and `O_NOCTTY`, as `ks-library read` opens files), that is a regular file, and whose status (`fstat()`) is the status in its row (`specs/scanner/spec.md` requirement 9). A candidate that can't be opened, or isn't a regular file, is passed over, with its reason kept; one whose status differs has changed since it was scanned, and is passed over too. If none is left, the track is *changed* if any candidate had changed, and otherwise *unavailable*, with the last candidate's reason; either way, it isn't asked for. It's sent with `start_analysis()`, with at most `kMaxClientLibraryJobs` waiting at once.

### The answers

13. **An analysis** (`FileAnalyzed`, whose segment `read_analysis()` accepted) is stored when its `hash_version` and hash are the track's, and its three versions are the run's:
    1. its cache file is written (requirement 8), from the copied beats and points;
    2. its analysis is written, as a result (requirement 2), replacing any the track had, in the current batch (requirement 18).

    The track counts `analyzed`. If the cache file can't be written (a full disk, a folder that can't be made), nothing is stored: the track has an error line, `<path>: can't write the analysis: <why>`, and counts `unavailable`.
14. **Another hash:** an analysis whose `hash_version` or hash isn't the track's is of other audio: the file changed after it was opened and checked. Nothing is stored; the track has an error line, `<path>: changed since the last scan`, and counts `changed`. The next scan reads the file again, and the run after it analyzes its new track.
15. **Other versions:** an analysis whose versions aren't the run's comes from a worker of another build than `ks-library`'s. Nothing is stored, so that a track isn't analyzed again at every run; the track has an error line, `<path>: analyzed by versions <b>.<l>.<w>, not <b>.<l>.<w>: is kool_spin from another build?`, and counts `unavailable`.
16. **Refused:** an `Error` `Refused`, or an analysis whose segment `read_analysis()` refused, which `ks-library` turns into `Error` `Refused` with the text `invalid analysis: <why>`, flags the track: its analysis becomes a refusal (requirement 2), with the run's versions, replacing any result it had. The cache file, if there is one, is left; it no longer matches anything. The track has a warning, `<path>: refused: <why>`, and counts `refused`. It isn't asked for again until one of the run's versions differs from those stored with the refusal, or `--all`.
17. **Unavailable and stopping:** as a scan's reads (`specs/scanner/spec.md` requirements 16 and 20). An `Error` `Unavailable` is asked for again, with the same file opened again, 1 s after that answer, and again 5 s after the second; a third leaves the track, with nothing written, an error line, `<path>: unavailable: <why>`, and a count of `unavailable`. `Error` `NotSupported` means that `kool_spin` is stopping: nothing more is asked for, and this track, every track still waiting, and every track not yet asked for, are unavailable, without asking again.

### Batches and being killed

18. **Batches:** the analyses and refusals are written in transactions, each of at most 500 tracks, and one is committed at least every 2 s while answers come in, and when the last is in. A track's cache file is written before the transaction that holds its analysis commits.
19. **Consistency:** a run killed at any moment, by a signal or a power cut that its storage survives, leaves each batch all there or not at all, and at most one `.tmp` file in the cache for each track that was being written; a later write of that track's cache file replaces it. Every result committed has a cache file that matches it, unless a power cut lost the file after the commit, or a later run was killed after replacing the file and before committing its row; either way, the next run finds that the file doesn't match, and analyzes the track again. `ks-library` installs no signal handlers (`specs/library-core/spec.md` requirement 27).

### `kool_spin`

20. **Connecting when needed:** the run connects to `kool_spin` (as `ks-library`, through `--runtime-dir`'s socket, with `ks-library read`'s default) only when the first track is about to be asked for. A run with nothing to analyze never connects, and doesn't need `kool_spin` running.
    - **If it can't connect,** it says so in one error line, and every track that needed analyzing is unavailable, without asking again.
    - **If the connection is lost,** or `kool_spin` stops answering (as `ks-library read` decides it: no answer for 10 s, then no `Pong` within 5 s), it says so in one error line, and every track still waiting or not yet asked for is unavailable. What was answered before is written. An analysis can take minutes, but the supervisor answers pings while its workers run, so a long analysis isn't a silence.

### `ks-library analyze`

21. **`ks-library [--library-dir <path>] [--runtime-dir <dir>] [--cache-dir <path>] analyze [--all] [<folder>...]`** is a writer: it holds the writer's lock for the whole run, so `scan` and `folder add` or `remove` are refused while it runs, and `search` isn't. A folder named is found as `scan` finds one (`specs/scanner/spec.md` requirement 25); naming one that isn't in the library fails with status 1, before anything is analyzed, and naming one twice covers it once. `--runtime-dir` is allowed with `read`, `analyze-file`, `scan`, and `analyze`; `--cache-dir` only with `analyze`, once; `--all` only with `analyze`, once. `--help` shows the new command and options.
22. **Output:**
    - **Standard output**, once the run is over, one line, unless no track had candidates:

      ```
      10000 tracks: 12 analyzed, 1 refused, 2 unavailable, 1 changed, 9984 unchanged
      ```

      Each track with candidates is exactly one of analyzed, refused, unavailable, changed, and unchanged, so those add up to the first number.
    - **Standard error**, one line each, as they happen, each starting `ks-library: `:
      - errors: `<folder>: offline: <why>`; `<path>: unavailable: <why>`; `<path>: changed since the last scan`; `<path>: can't write the analysis: <why>`; `<path>: analyzed by versions …` (requirement 15); and `kool_spin`'s connection failing or being lost;
      - warnings, starting `ks-library: warning: `: `<path>: refused: <why>`;
      - while tracks are being analyzed, every 10 s: `ks-library: analyzed <n> of <m> tracks`, where `<n>` counts the tracks answered, and `<m>` those that need analyzing.

      `<path>` is the full path of the file asked for, or for a track that wasn't asked for, of its last candidate, printed as `ks-library scan` prints paths.
23. **Exit status:** 0 when no music folder was offline, and every track that needed analyzing was analyzed or refused; 1 otherwise (an offline folder, an unavailable or changed track, `kool_spin` unreachable or lost), and for the failures of `specs/library-core/spec.md` (the lock, the database) and of the cache folder (requirement 5); 2 for a usage error. A refused track doesn't make it 1. A library with no tracks prints nothing, and exits 0.
24. **Folders named:** with music folders named, only their files are candidates, so a track is analyzed only if one of its present files is in them, and from one of those files.

### The API

25. **`<ks/library/analyze.h>`** holds, at least:
    - **an analyst:** an abstract class with `start_analysis(int file)` and `next_analysis(timeout)`, shaped as `ks::client::Session`'s, with the scan's `ReaderFailure` for its failures, so that `analyze()` doesn't depend on `ks::client`. Its answers carry the request ID, and either the `msg::Analysis` with the `analysis::Analysis` already copied out of its segment, or an `Error`. `ks-library` gives it one that wraps a `Session`, calls `read_analysis()` on each segment, and turns a segment that it refuses into `Error` `Refused` (requirement 16); tests give it their own;
    - **`analyze(database, cache_folder, options, connect)`**, where `options` hold the folders to cover (all, if empty), `--all`, the run's start time, the run's versions, the two waits before asking again (1 s and 5 s in `ks-library`), the batch limits (500 tracks and 2 s), and how often the progress line comes (10 s), and `connect` is called once, when the first track is about to be asked for, and returns an analyst or why there isn't one;
    - **its report:** the counts of requirement 22; every line for standard error, in order, also given to a callback as it happens; and whether the run was whole (requirement 23).
26. **`<ks/library/analysis_cache.h>`** holds the cache folder's default path, worked out as requirement 5 says from given values, as `library_directory_path()` is, and from the environment; a track's cache file's path; and `write_cache_file()`, `check_cache_file()`, and `read_cache_file()` (requirements 7 to 9).
27. **`<ks/library/analyses.h>`** holds a way to list every analysis, with every column, for tests and later commands. The acceptance tests fix these headers' names and the declarations they use; the build may add to them.
28. **Errors are values:** as in `specs/library-core/spec.md` requirement 29. A database error during a run ends it, with status 1; what was committed stays.
29. **`ks::library` still doesn't link** FFmpeg, TagLib, qm-dsp, libebur128, the engine, `ks::analysis`, or `ks::client`. It links `ks::analysis_results`, which has no dependencies, for `analysis::Analysis` and the versions.
30. **The run's versions** are an option of `analyze()`, which `ks-library` sets to `kBeatsVersion`, `kLoudnessVersion`, and `kWaveformVersion`, so that tests can show what happens when one is raised without building another analyzer.

### Fuzzing

31. **`ks_analysis_cache_fuzz`** gives `read_cache_file()` and `check_cache_file()` a file whose bytes come from the input, with a track and an analysis whose values come from it too. Neither may crash or trip a sanitizer, and what `read_cache_file()` accepts must satisfy requirement 9. It runs 1,000,000 inputs clean under the `fuzz` preset.
32. **`ks_library_args_fuzz`** reaches `analyze` and its options, and still runs clean under the `fuzz` preset.

### The documents

33. **Done interactively,** since a loop can't edit protected files: ADR 0004, with this spec, as requirement 35 says; and `CLAUDE.md`'s status, which records step 6b, once it's built.
34. **`list_files()`** (`<ks/library/files.h>`) doesn't change.
35. **ADR 0004** changes with this step:
    - **§2:** an analysis that's refused flags its track, not its file, with the analyzer versions it was refused by; the track isn't tried again until one of them changes, or `--all`. An analysis of other audio than the track's (the file changed after the scan) isn't stored.
    - **§6:** the cache holds the beats as well as the waveform, in one file per audio hash, whose header records the analyzer versions that made it; `--cache-dir` names another folder, and the state folder's rules apply to it.
    - **§8:** the beats are stored in the cache file, not the database, which keeps the grid as found, the loudness, and the versions.
    - **Consequences,** "Two stores": the cache holds the beats too.

## Acceptance criteria

The tests are in `tests/acceptance/analysis-storage/`. Each uses library, cache, and music folders of its own, in a temporary directory, never the user's.

**The fake analyst:** most tests run `scan()` with the scanner's fake reader (`tests/acceptance/scanner/fake_reader.h`) to fill the library, then `analyze()` in the test's own process, with an analyst the tests provide instead of `kool_spin`. What it answers comes from the same script as the fake reader's, with settings of its own: a BPM or no grid, how many beats and points, the loudness, a refusal, `Unavailable` a given number of times before it answers, another hash, other versions, or to wait until the test lets it go. Its beats and points follow from the script, so a test can check every byte of a cache file. It counts what it's asked for. These tests don't start `kool_spin`, so they run in the build loop's sandbox.

**Timing:** following `docs/process.md`'s two tiers, the `[auto]` tests count what the run does (what it opens, and what it asks for), and their deadlines only catch a hang. How long a run with nothing to do takes is a `[hardware]` criterion.

**Through `kool_spin`:** the tests that start `kool_spin` follow `specs/analysis-job/spec.md`'s rules, with `ks_fake_analysis_worker` where a test needs a worker to crash. The build loop's sandbox blocks them (`CLAUDE.md`); the maintainer runs them.

The schema (`schema_test.cpp`):

- [ ] `[auto]` **Version 4:** a new library is at version 4, with the table and columns of requirement 1. A version 3 library with files and tracks, written by the step 5 schema, is migrated, after a backup, and keeps its files, tracks, and search index, with no analyses. Inserting an analysis with both `refused` and a `sample_rate`, with neither, with a `bpm` and no `first_beat`, and with a version of 0, fails. (test: "Analysis storage: schema version 4")

The cache (`cache_test.cpp`):

- [ ] `[auto]` **The cache folder:** the default path follows requirement 5 for each combination of `XDG_CACHE_HOME`, `HOME`, and the account's home, set, unset, and relative, on the platform the test runs on. `analyze` with a `--cache-dir` that's a file, or that others can write, fails with status 1, and analyzes nothing. (test: "Analysis storage: the cache folder")
- [ ] `[auto]` **The file:** a cache file written for a track with 3 beats and 5 points is at the path of requirement 6, with modes 0600 and 0700 on it and its folders, and its bytes are exactly requirement 7's, checked byte by byte. `read_cache_file()` gives back the same beats and points, and `check_cache_file()` accepts it. Writing it again with other values replaces it whole, and leaves no `.tmp` file. (test: "Analysis storage: a cache file")
- [ ] `[auto]` **Files that don't match:** `check_cache_file()` refuses, and `read_cache_file()` too, a missing file, a folder in its place, a file one byte short and one byte long, and a file with each header field changed in turn (magic, layout version, hash, hash version, each version, rate, frames, counts, and frames per point); `read_cache_file()` also refuses beats that don't increase, and a beat at `frames`. A header whose counts would overflow the size arithmetic is refused, not read past. (test: "Analysis storage: cache files that don't match")

Analyzing (`analyze_test.cpp`), with the fake analyst:

- [ ] `[auto]` **A first run:** after a scan, each track is asked for once, from its first candidate, and gets a result with the values the analyst gave, the run's versions, and `analyzed_at` the run's start; its cache file matches, and holds the analyst's beats and points. Two files of one track are one analysis, asked for once. A track with no grid, and one with no integrated loudness or true peak, have those columns empty. Standard output's line counts every track `analyzed`, and the run is whole. (test: "Analysis storage: a first run")
- [ ] `[auto]` **Nothing to do:** a second run asks for nothing, never calls `connect`, opens no music file (each made unreadable, mode 000, as a user other than root), counts every track `unchanged`, and is whole. `--all` asks for every track again. (test: "Analysis storage: a run with nothing to do")
- [ ] `[auto]` **What needs analyzing:** after a first run, deleting one cache file, truncating another, and replacing a third with another track's makes the next run ask for those three tracks, and only them. With the run's beats version raised, every track is asked for; then with the loudness version raised, and then the waveform version, every track again; each time the stored versions are the new ones. (test: "Analysis storage: which tracks need analyzing")
- [ ] `[auto]` **Which file:** a track whose first candidate is missing (marked by a scan), whose second can't be opened (mode 000), and whose third is readable, is analyzed from the third. A track whose only candidate changed after the scan (its contents rewritten) isn't asked for, has an error line with `changed since the last scan`, counts `changed`, and makes the run not whole. A track whose files are only in a music folder that isn't named isn't counted; naming that folder covers it. A music folder that's been deleted has an error line with `offline: `, and its tracks aren't counted. (test: "Analysis storage: which file is analyzed")
- [ ] `[auto]` **Refused:** a refused track has a refusal with the analyst's text and the run's versions, and every result column empty; it has a warning with `refused: `, counts `refused`, and the exit status is 0. A track that had a result and is refused (under `--all`) loses the result. A later run doesn't ask for a refused track; with one of the run's versions raised, it does, and a result clears the refusal. (test: "Analysis storage: refused tracks are flagged")
- [ ] `[auto]` **Answers that aren't stored:** an analysis with another hash has an error line with `changed since the last scan`, counts `changed`, and stores nothing, cache file included; one with other versions has an error line with `analyzed by versions`, counts `unavailable`, and stores nothing. A run in which each happens isn't whole. A cache folder made unwritable (mode 0500) partway makes the tracks after it unavailable, with `can't write the analysis: `, and stores nothing for them. (test: "Analysis storage: answers that aren't stored")
- [ ] `[auto]` **Unavailable:** a track that's `Unavailable` once is asked again, no sooner than the first wait, and stored. One that's `Unavailable` three times isn't stored, has an error line with `unavailable: `, counts `unavailable`, and makes the run not whole; the next run asks for it. A track with a result that's `Unavailable` three times under `--all` keeps its result. A `NotSupported` answer makes every track not yet answered unavailable, without asking again. One that can't connect has every track unavailable, and isn't whole. (test: "Analysis storage: unavailable tracks")
- [ ] `[auto]` **Batches:** while the analyst holds its 1,201st answer, a separate read-only connection sees at least 1,000 analyses, each with a matching cache file. With the batches' time limit set to 100 ms, while the analyst holds an answer, the analyses answered before it become visible, within a 10 s deadline. (test: "Analysis storage: written in batches")
- [ ] `[auto]` **Scans don't analyze:** a scan of a library with analyses, through files that change, move, and go missing, never changes `analyses`, and writes nothing to the cache folder. (test: "Analysis storage: a scan doesn't analyze")

Killed and timed (`killed_test.cpp`), with a helper program the tests build, which scans and analyzes through `ks::library` with the fake reader and the fake analyst, and prints each batch it commits:

- [ ] `[auto]` **Killed mid-run:** a first run over 2,000 tracks, killed with `SIGKILL` 20 times at random moments: each time, `PRAGMA integrity_check` says `ok`, every analysis the helper reported is there, and every result has a cache file that matches it. Each run after a kill asks only for the tracks without an analysis; the last, unkilled, ends whole, with an analysis for each of the 2,000 tracks. (test: "Analysis storage: killed mid-run")
- [x] `[hardware]` **A run with nothing to do takes seconds:** 10,000 tracks in 100 folders, analyzed by the helper with the fake analyst, then a second run by `ks-library analyze`, in a `release` build, from a warm cache, with no `kool_spin` running, prints `10000 tracks: 0 analyzed, 0 refused, 0 unavailable, 0 changed, 10000 unchanged` in under 2 s, on the Linux desktop and the MacBook. (test: "Analysis storage: timing a run with nothing to do")

`ks-library analyze` with `kool_spin` (`ks_library_analyze_test.cpp`):

- [ ] `[auto]` **Real files:** step 6a's FLAC fixture and a click-track WAV, scanned and analyzed with the real worker: each track's analysis and cache file hold what `Analyzer` gives for its samples in the test's own process, with the versions of `<ks/analysis/versions.h>`; standard output is exactly the line of requirement 22, and the status is 0. A second run starts no worker. (test: "ks-library analyze: real files")
- [ ] `[auto]` **A worker that crashes:** with `ks_fake_analysis_worker`, two tracks, one of whose files crashes its worker after its `Pong`: the other is stored, the first is flagged with a refusal naming signal 11 and has a warning, and the status is 0. A second run asks for neither, so it needs no `kool_spin`. The tracks' rows are written by the test, since the fake worker reports one hash for every analysis, and its reads another hash version. (test: "ks-library analyze: a worker crash flags its track") (Amended with the acceptance tests: it was three tracks, two of them stored, which needs two hashes.)
- [ ] `[auto]` **An invalid result:** a fake worker whose segment has beats that go backwards flags its track with a refusal starting `invalid analysis: `, and writes no cache file for it. (test: "ks-library analyze: an invalid result")
- [ ] `[auto]` **`kool_spin` lost:** with no `kool_spin`, a run with tracks to analyze exits with status 1, with one line saying it can't reach `kool_spin`, and stores nothing. With `kool_spin` killed while a job is held, the run exits with status 1, and what was answered before is stored. (test: "ks-library analyze: without kool_spin")

The command line (`cli_test.cpp`):

- [ ] `[auto]` **Usage:** each of these exits with status 2, a line starting `ks-library: `, nothing on standard output, and no library or cache folder created: `analyze --all --all`; `scan --all`; `--cache-dir` with `scan`, `search`, and `read`; `--cache-dir` twice; an empty `--cache-dir`; an empty folder path. `analyze` naming a folder not in the library exits with status 1 and analyzes nothing. `--help` mentions `analyze`, `--all`, and `--cache-dir`. (test: "ks-library analyze: usage")
- [ ] `[auto]` **Fuzzed:** `ks_library_args_fuzz` reaches `analyze`, and `ks_analysis_cache_fuzz` runs 1,000,000 inputs, both clean under the `fuzz` preset; the cache target's checks run on inputs of the test's own in every preset. (fuzz targets: `ks_library_args_fuzz`, `ks_analysis_cache_fuzz`; test: "Analysis storage: the fuzz target's checks")

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged, except "Search: schema version 3", which counts from `kSchemaVersion` (see **Context**), and `ks_library_args_fuzz`'s seeds.
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [x] `[manual]` **Real music,** on Linux and macOS: `ks-library analyze` over the maintainer's library analyzes every track, with no `refused` that the file doesn't deserve; for a few tracks, the stored BPM, folded, and loudness are what `ks-library analyze-file` prints for them. A second run analyzes nothing. Deleting the cache folder makes the next run analyze every track again.
- [x] `[manual]` **While playing,** on the Inpulse 500: `ks-library analyze` over a few hundred tracks while a deck plays causes no audible fault, and `late_blocks` in `ks-play status` doesn't rise.

## Out of scope

- **Showing a stored analysis** from the command line: `ks-library search` still prints the `bpm` tag (open question 3). The tests read the database through `<ks/library/analyses.h>`, and the cache through `read_cache_file()`.
- **A BPM range setting:** the grid is stored as found; whoever shows it folds it with `kDefaultBpmRange` until there is a setting.
- **Pruning** analyses of tracks with no files, and cache files with no analysis, and a command to clear the cache: later, with pruning tracks (`specs/scanner/spec.md`).
- **Analyzing only what changed:** a version raised for one analyzer analyzes the whole track again, since the job decodes once for all three.
- **Checksums in cache files:** the size and the header are checked at every run, and the beats when read; the points are bytes that any value can be.
- **Cue points, crates, and playlists:** later steps.
- **The BPM evaluation:** step 7.

## Open questions

None. The maintainer approved these on 2026-12-16, with the spec:

1. **A refusal flags the track, not the file** (requirements 2 and 16). Analysis belongs to the track, and two copies of one audio decode alike, so a second copy would be refused too. ADR 0004 §2 has the flag record the file's status, and retry when it changes; here a changed file that keeps its audio keeps its track, and its track's refusal, until a version changes or `--all`.
2. **A file that changed since the scan isn't analyzed** (requirements 12 and 14): its status is checked when it's opened, and its hash when the answer comes. It's an error, `changed`, with status 1, since the user's next step is a scan. Storing the analysis against whichever track has the hash it reports would store analyses of audio the library doesn't know yet.
3. **Seeing a stored analysis:** nothing in 6b prints one (**Out of scope**), and the manual check compares through `sqlite3`. A column for the analyzed BPM in `search`'s output would change its seven fields, and a `ks-library show <file>` command can come when it's needed.
4. **The cache file's name has the hash, not the versions** (requirement 6), which amends ADR 0004 §6's "one file per audio hash and analyzer version": a new version replaces the file, rather than leaving the old one behind, and its header says which versions made it. Files are spread over 256 folders by the hash's first byte. No checksum (**Out of scope**).
5. **Answers from other versions aren't stored** (requirement 15): a `ks-worker` from another build than `ks-library`'s would otherwise store versions that the next run finds wrong, and analyze every track again at every run.
6. **The writer's lock is held for the whole run,** which can take an hour or more for a first run over a large library; meanwhile `scan` and the folder commands are refused, and `search` works. Interrupting it with Ctrl-C is safe, and the next run carries on.
7. **The batch limits, retries, and progress line** are the scan's: 500 tracks and 2 s; 1 s and 5 s; every 10 s.
