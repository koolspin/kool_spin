# ADR 0004: Library and analysis

- **Status:** Accepted
- **Date:** 2026-12-06

## Context

Phase 2 of the [roadmap](../roadmap.md) builds the track library and its analysis: a SQLite database of tracks, a scanner, full-text search, and analysis in worker processes (beat grid and BPM, loudness, waveform summaries), with a BPM evaluation that CI checks.

The earlier ADRs settle part of it:

- [ADR 0001](0001-tech-stack.md) chose SQLite with FTS5 and SQLiteCpp, TagLib, qm-dsp (vendored), and libebur128.
- [ADR 0002](0002-reliability-and-process-model.md) puts the database in the UI process, with one process owning it, in WAL mode with `synchronous=FULL` and rotating backups at startup. It puts tag reading and analysis in disposable workers, and a worker that crashes flags its file.
- [ADR 0003](0003-engine-threading-ipc-and-memory.md) makes the supervisor the hub of every socket, and the only process that starts the others. It also says the session journal's content fingerprints arrive in Phase 2.

That leaves open:

- who owns the database before the UI exists;
- how that owner gets workers;
- how much library work may run while a set plays;
- what identifies a track;
- whether folders are watched;
- where results are stored;
- the shape of a beat grid;
- how BPM accuracy is measured and gated.

Constraints:

- The exit criteria:
  - search over 100,000 tracks in under 20 ms at p95;
  - a rescan of 10,000 unchanged tracks in seconds;
  - a BPM baseline that CI enforces;
  - a worker crash that flags its file while the scan continues;
  - a database that stays consistent when its owner is killed mid-write;
  - no audio underruns while scanning and analysis run at full load.
- The supervisor links nothing but the standard library (ADR 0002).
- The music is never modified (ADR 0002 §6).
- DJs edit tags often, and move and rename files.
- AI agents write most of the code. When two designs are otherwise equal, we take the one that the compiler, the sanitizers, the fuzzers, and the tests can check.

## Decision

### 1. The library's owner

- **`ks-library`**, a command-line tool, owns the database in Phase 2. Its code lives in `ks::library`, a library with no Qt, which the UI process (`ks-ui`) hosts from Phase 3 on, as ADR 0002 says.
- **It's a client of the supervisor.**
  - It connects to `kool_spin`'s socket like `ks-play`, and asks the supervisor for the jobs that need a worker.
  - Library commands therefore need `kool_spin` running, with an engine. Without an audio device, that is `kool_spin -- --backend null`.
  - It reads and writes the database itself; the supervisor never touches it.
- **One writer, any number of readers.**
  - A process that writes holds an exclusive lock on a file beside the database, as the state folder's locks do (ADR 0003 §12). A second writer is refused, and says which process holds the lock.
  - Read-only commands, such as `search`, open the database read-only and take no lock. WAL mode lets them run during a scan. One that finds the database at an older schema version migrates it first, as a writer, through the lock (`specs/library-core/spec.md`).

### 2. Library jobs through the supervisor

- **New messages.**
  - `ks-library` opens the file, and asks the supervisor for a job on it, passing the file's descriptor. The supervisor queues the job, starts a worker for it, and passes the result back. It never opens a library file itself, or makes a call that could wait for its drive. (Amended in step 3b: `ks-library` was to name the file.)
  - Every new message is parsed by the hand-written parser and fuzzed, like the rest of the protocol (ADR 0003 §6).
- **Job kinds.**
  - Reading a file reads its tags with TagLib and hashes its audio (section 4).
  - Analyzing a file decodes it and produces its beat grid, loudness, and waveform summary (section 8). It also hashes the packets it decodes, as reading does, and reports that hash, so that an analysis is stored against the audio that was analyzed, even if the file changed after the scan. (Added in step 6a.)
  - The worker is still `ks-worker`, one job per process (ADR 0002).
- **Bulk results** go through a shared-memory segment that the supervisor creates and passes to the worker and to `ks-library` (ADR 0003 §7). A waveform summary is larger than a message, which is at most 64 KiB. Small results, such as tags, a hash, a grid, or loudness, travel in messages. The supervisor passes the segment to `ks-library` only once the worker has been reaped, so that nothing writes it while it's read. (Added in step 6a.)
- **Results are untrusted.** `ks-library` validates everything a worker sends (lengths, ranges, text encoding) before it writes anything, and the result parsers are fuzzed.
- **A worker that crashes, hangs, or refuses a file** ends that job only. The supervisor tells `ks-library` that the file was refused, and `ks-library` flags it:
  - the flag records the file's status (section 4), the job's kind, and the analyzer's version;
  - the file isn't tried again until its status or the analyzer's version changes;
  - the scan carries on.

  An analysis that's refused flags its track, not its file, with the analyzer versions that refused it: two copies of one audio decode alike. The track isn't analyzed again until one of those versions changes, or `ks-library analyze --all` asks. An analysis of other audio than its track's, from a file that changed after the scan, isn't stored. (Amended in step 6b.)
- **A drive that fails, or a worker that can't start,** says nothing about the file, so it doesn't flag it: the supervisor answers that the job is unavailable, and `ks-library` can ask again later. (Added in step 3b.)

### 3. How much library work runs at once

- **Its own queue.** Library jobs queue separately from deck loads, and a deck load always starts first.
- **The pool's size.**
  - While no deck plays, at most half the logical cores run library jobs, and never more than 4.
  - While any deck plays, at most 1 does.
  - A job already running when a deck starts is allowed to finish. `kool_spin --library-workers <n>` sets the first limit.
  - While the engine restarts, no library job starts. (Added in step 3b.)
- **Low priority.** A worker started for library work lowers its own priority before it does anything else. On Linux and macOS alike, it uses `setpriority` to `nice` 10, or its current nice value if that's higher. (Amended in step 3a: macOS's `PRIO_DARWIN_BG` put the worker in a scheduling band so low that it took about 300 ms to notice a stop, against the 100 ms every worker keeps. Its disk throttling made no measurable difference; if scans prove to slow track loads, throttling their disk access is the next step.) Workers that decode for a deck keep normal priority.
- **The check** is the last exit criterion: a full scan and analysis of a real library while 4 decks play on the Inpulse 500, with no late blocks.

### 4. What identifies a track

- **A track is its audio, not its file.**
  - The worker reads the file's compressed audio packets through FFmpeg, without decoding them, and hashes them in order with xxHash (XXH3, 128 bits).
  - Tags, cover art, and container headers aren't part of the hash, nor are ID3v1 and APEv2 tags at the end of the file, which FFmpeg would otherwise put in the last packet (amended in step 3b). So a moved, renamed, or retagged file is the same track, and keeps its analysis and cue points.
  - A re-encoded file, or one whose audio was edited, is a new track and is analyzed again.
- **Files and tracks are separate.**
  - A file is a path, its tags, and its status. A track is an audio hash and its analysis.
  - Two copies of the same audio are two files of one track.
  - Tags belong to the file, because two copies can be tagged differently. Analysis and cue points belong to the track, because they're positions in its audio.
- **The fast path.**
  - A scan compares each file's status with the database: size, modification time, and status-change time (`ctime`), in nanoseconds. (Amended in step 4: it was size, modification time, device, and inode. Removable drives get new device numbers when they're mounted again, and on Linux, FAT and exFAT drives get new inode numbers at every mount, so every rescan of such a drive would read every file again. The status-change time also catches a retag by a tagger that keeps the modification time.)
  - It skips an unchanged file without opening it. That's what makes a rescan of 10,000 unchanged files take seconds.
  - A file whose status changed, and a new file, are read by a worker. `ks-library scan --full` reads every file.
- **Moves.**
  - A file that has disappeared is marked missing, not deleted, so it keeps its place in crates and playlists if it comes back.
  - When a new file's hash matches a missing file's track, in any library folder, the new path takes the missing file's place, and the file keeps its row; its tags are read again from the new path.
- **Not an acoustic fingerprint.** Chromaprint matches re-encodes too, but only by similarity. Grid and cue positions can't be carried across encodes anyway, because each encode starts its audio at a different sample. A "same recording" link for finding duplicates, or for replacing an MP3 with a FLAC, can come later on top of this.
- **The session journal** (ADR 0003 §14) is unchanged in Phase 2. It keeps a file's path, size, and modification time. Once decks load from the library, in Phase 3, it can record the track's hash.

### 5. Folders and scanning

- **Library folders** are the folders the user adds to the library. `ks-library scan` rescans them incrementally (section 4), and writes in batches, each a transaction.
- **What counts as music** is decided by the file's extension, from the formats the read job knows. Hidden files and folders are skipped, which leaves out the `._` files macOS writes on FAT drives. Symbolic links to files are followed, and those to folders aren't. A file whose path isn't valid UTF-8, or has a control character, or is too long for the system to open (over 4,095 bytes on Linux, 1,023 on macOS), is skipped and reported. (Added in step 4.)
- **An offline folder,** one that doesn't exist, or that holds no music where the library has files, is skipped, and its files are left as they were, so that an unplugged drive doesn't mark its files missing. (Added in step 4.)
- **`kool_spin` only when needed:** a scan connects to the supervisor when the first file needs a worker, so a rescan with nothing to read doesn't need `kool_spin` running. (Added in step 4.)
- **No live notifications in Phase 2.** A command-line tool that exits when its command finishes can't watch anything. inotify (Linux) and FSEvents (macOS) arrive in Phase 3, in the UI process, which keeps running and has a screen to show the changes on.
- **Never written to.** The scanner opens music files read-only, and only workers parse them.

### 6. Storage

- **The database.**
  - `library.db` lives in `$XDG_DATA_HOME/kool_spin/` on Linux (by default `~/.local/share/kool_spin/`), and in `~/Library/Application Support/kool_spin/` on macOS. `--library-dir` names another folder.
  - The same rules as the state folder apply: never on a network file system, and never in a folder that the group or others can write.
- **What it holds:**
  - files and their tags;
  - tracks and their analysis. Removing a library folder drops its files, but keeps their tracks, so that their analysis comes back if the folder is added again (added in step 4);
  - the files that failed (section 2);
  - cue points, crates, playlists, and library folders;
  - the schema version.
- **Writing.**
  - The SQL is hand-written, and migrations are versioned and numbered (ADR 0001).
  - The database runs in WAL mode with `synchronous=FULL` (ADR 0002 §6).
  - A database newer than the program is refused, not opened.
- **Backups.**
  - The writer copies the database with `VACUUM INTO` to `backups/library-<time>.db`, beside it, and keeps the last five.
  - It makes one when it opens the database, if the newest backup is more than 24 hours old, and always before a migration. A command-line tool opens it at every write command, so a backup at every start would leave five copies from minutes apart.
  - A failed backup is a warning, not an error, except before a migration, which it stops: the migration is the change a backup is for.
- **Waveform summaries live outside the database,** in a cache folder: `$XDG_CACHE_HOME/kool_spin/` (by default `~/.cache/kool_spin/`), or `~/Library/Caches/kool_spin/`. `--cache-dir` names another folder, and the state folder's rules apply to it. (Amended in step 6b.)
  - There is one file per audio hash, written atomically, which holds the track's beats as well as its waveform. Its header records the analyzer versions that made it, so a new version replaces the file rather than leaving the old one behind. (Amended in step 6b: it was one file per audio hash and analyzer version, with the waveform only.)
  - At 3 bands and about 100 points a second, a 6-minute track's summary is about 108 KB, or about 10 GB for 100,000 tracks, which a backup at every start can't copy.
  - The summaries can always be made again, so the system may clear the cache. A missing summary, or one that doesn't match the track's analysis in the database, means analyzing the track again.

### 7. Search

- **An FTS5 index** over each file's title, artist, album, genre, comment, remixer, label, and path relative to its music folder, using the `unicode61` tokenizer with diacritics removed, and prefix indexes of one, two, and three characters, so that typing a word's start finds it. (Amended in step 5: it was the file name, not the path, which leaves out the folders DJs sort music into; remixer and label were added, since DJs search by them.) It is an external-content table over `files`, which triggers on `files` keep in step with it, whatever writes the files.
- **The query** is parsed by our own code, never passed to FTS5 as its syntax: words, quoted phrases, and field filters (`artist:daft`), split into tokens by the index's own tokenizer. Every term's last token matches as a prefix, and terms are combined with AND. A term with no letters or digits is dropped, since FTS5 would match it against nothing.
- **Results are ordered by artist and title, not ranked, and capped:** 200 by default, and at most 1,000, so a search never returns 100,000 rows. Only files that are present and were read are returned. (Amended in step 5: they were to be ranked. FTS5's bm25 scores every match before the cap applies, and a prototype measured it at 72–98 ms at p95 for queries typed a letter at a time, against about 14 ms for artist and title order.)
- **Measured** on a synthetic library of 100,000 tracks, made by a generator in the repo: under 20 ms at p95, in the hardware tier, on the reference machines. CI checks instead that a search uses the index.

### 8. Analysis

- **One job decodes a file once** and runs everything on the result:
  - qm-dsp's beat tracker, for the beats;
  - libebur128, for integrated loudness, loudness range, and true peak;
  - a 3-band waveform summary. (Decided in step 6a: the bands are split at 250 Hz and 4 kHz by Linkwitz-Riley crossovers, and each point, `rate / 100` frames or about 10 ms, holds each band's peak as one linear byte.)
- **A constant beat grid.**
  - It is a BPM and the position of the first beat, fitted to the whole track's onsets, and the detected beats follow its tempo. (Amended in step 7b: it was fitted to the detected beats, whose tempo was chosen from windows of about 6 seconds, and was often two thirds of the true one.)
  - The beats themselves are stored too, so that variable grids, for live drummers and old records, can come later without analyzing again. They're stored in the track's cache file, beside its waveform, not in the database, which keeps the grid as found, the loudness, and the versions: as 64-bit frames, the beats of 100,000 tracks would be about 600 MB, copied into every backup. Losing the cache file means analyzing the track again. (Amended in step 6b.)
  - The BPM is folded into a range, to avoid double or half tempo. The range is a setting, and its default is chosen by the evaluation (section 9). (Amended in step 6a: the worker reports the grid as found, and whoever shows or stores it folds it, so that a new range doesn't mean analyzing again. The range may be wider than an octave, at least one; a tempo inside it isn't moved. The provisional default was 60 to 175 BPM. Amended in step 7b: the default is 65 to 140, the maintainer's choice, so that hip-hop isn't shown at twice its tempo; each user can set their own. The evaluation keeps scoring at 60 to 175.)
- **Versions.** Each analyzer has a version number, stored with each result. Changing an analyzer's output means raising its version. Tracks are then analyzed again by `ks-library analyze`, never by a scan on its own.
- **Positions are in frames of the file's audio,** at its sample rate, like the engine's (ADR 0003 §9).

### 9. BPM evaluation

- **Two tiers:**
  - **Every pull request:** a synthetic set, generated in the repo, of drum patterns and click tracks at known tempos, phases, and lengths. It runs in minutes, and catches a broken analyzer.
  - **Nightly,** with the stress jobs: [GiantSteps Tempo](https://github.com/GiantSteps/giantsteps-tempo-dataset), 664 two-minute previews of electronic dance music. Its audio is downloaded by a script, and can't be committed; CI caches it. (Amended in step 7a: Beatport's preview links answer 404 since at least 2026-12-18, and the audio comes from the copy that the dataset's own script now fetches first, at JKU. The tempos scored are Schreiber and Müller's corrected annotations of 2018, under CC BY 4.0, not the original ones; the dataset's repository states no licence, and CC BY-SA 4.0 was the GiantSteps key dataset's.)
- **Scoring:**
  - Accuracy1 counts a result within 4% of the annotated tempo.
  - Accuracy2 also accepts double, triple, half, and a third of it.
  - On the synthetic set, whose beats are known, a grid score also counts a grid within 0.1% of the tempo (or of half or twice it) that keeps every beat within 10 ms of one of its lines: a tempo within 4% drifts a beat off within 25 beats. (Added in step 7a.)
- **The baseline** is a file in the repo, with each set's scores and each track's result.
  - A run that drops Accuracy1 or Accuracy2 by more than one point fails.
  - An improvement updates the baseline, which needs the maintainer's label.
- **Protected:** the datasets' annotations, the synthetic generator, the scoring code, and the baseline are protected paths, so the tuning loop can't change what it's measured against.
- **If the audio can't be downloaded,** the nightly job says so and fails, and the synthetic gate still runs.

### 10. Dependencies

| Library | Version, licence | Where |
|---|---|---|
| SQLite, with FTS5 | 3.54.1, public domain | `ks-library`; the UI from Phase 3 |
| SQLiteCpp | 3.3.3, MIT | `ks-library`; the UI from Phase 3 |
| TagLib | 2.3.1, LGPL-2.1-only or MPL-1.1 | Workers |
| libebur128 | 1.2.6, MIT | Workers |
| xxHash | 0.8.4, BSD-2-Clause | Workers |
| qm-dsp | vendored in `third_party/`, GPL-2.0-or-later | Workers |

All but qm-dsp come from vcpkg at the pinned baseline. All are compatible with GPL-3.0-or-later. xxHash is new; this ADR adds it to ADR 0001's table and ADR 0002's workers.

### 11. The steps

One pull request each. A step built by a loop gets its spec and acceptance tests interactively first (`docs/process.md`).

0. **This ADR**, with its amendments to ADRs 0001 and 0002, the roadmap, and `CLAUDE.md`. Interactive.
1. **Dependencies and build:**
   - the vcpkg additions;
   - qm-dsp vendored, with its own target;
   - a smoke test for each library, on Linux and macOS.

   Interactive.
2. **Library core:**
   - `ks::library` and `ks-library`;
   - schema version 1 and migrations;
   - opening, the writer lock, and backups;
   - the library-folder commands.

   Built by a loop. Closes: the database stays consistent when its owner is killed mid-write.
3. **Library jobs:**
   - the messages, the supervisor's queue and pool (sections 2 and 3);
   - the worker job that reads tags and hashes audio, with the tag reader and the new messages fuzzed.

   Interactive.

   Then, before step 4 stores any hash, **the hash on real files** (amended in step 3b, whose manual check found a retagged MP3 whose hash changed):
   - a tool that hashes every file in a copy of the maintainer's library, retags each with TagLib, hashes it again, and lists each file whose hash changed, with the cause;
   - for each cause it finds, a test with a file of that shape, built from the fixtures, and the read-job spec amended to say what the hash does.

   Interactive. Changing the hash now costs nothing; once step 4 stores hashes, it means reading every library again.
4. **Scanner:** the fast path, new, changed, moved, and missing files, batches, and flags. Built by a loop. Closes:
   - a rescan of 10,000 unchanged tracks in seconds;
   - a worker crash flags its file while the scan continues.
5. **Search:**
   - the FTS5 index and the query syntax;
   - `ks-library search`;
   - the synthetic library generator.

   Built by a loop. Closes: search in under 20 ms at p95. It needs only step 2, so it can run in parallel with steps 3 and 4. (Amended in step 5: the generator is written interactively, with the acceptance tests, and protected, since it decides what the criterion is measured against, as section 9's synthetic set does.)
6. **Analysis,** in two parts (amended in step 6a, as step 3 was split):
   - **6a, the analysis job:** the analyzers, the job in the worker, its messages and result segment, the supervisor's side, and `ks-library analyze-file`, which prints a file's analysis without touching the database. Interactive.
   - **6b, storing it:** the schema, the waveform cache, analyzer versions and flags, and `ks-library analyze`, the only command that analyzes tracks: a scan never does. Spec interactively, then a loop.
7. **BPM evaluation:**
   - the synthetic set and GiantSteps;
   - scoring, the baseline, and the CI gates.

   Interactive, since all of it is protected. Then a loop tunes the analyzer against it. Closes: the baseline, and CI failing on regressions. (Amended in step 7a, as steps 3 and 6 were split:)
   - **7a, the evaluation:** everything above, and both baselines for the analyzer as it is. Interactive.
   - **7b, tuning:** a loop changes the analyzer against the evaluation, with a spec of its own, and the default BPM range is chosen from its results.
8. **Closeout:** the maintainer's full-load check on the Inpulse 500 (section 3). Done on 2026-12-22, on Linux and macOS, with no late blocks; `docs/roadmap.md` has the numbers.

## Consequences

- **`kool_spin` must run for library commands that need workers,** with an engine, even when nothing plays. Headless, that means `--backend null`.
- **The supervisor grows again:** new messages, a second job queue, and a pool whose size follows the decks. It stays single-threaded and dependency-free.
- **Analysis is slower during a set:** one low-priority worker at a time.
- **A retagged file is read again** (tags and hash), but not analyzed again. A re-encoded file is analyzed again, and its cue points don't follow it.
- **Changes are seen at the next scan,** not as they happen, until Phase 3.
- **Two stores:** the database, which is backed up, and the cache of beats and waveforms, which can be lost and rebuilt.
- **Live drummers and old records** get a constant grid until variable grids arrive.
- **The nightly BPM gate depends on a copy of the GiantSteps audio** at JKU, since Beatport's preview links have gone (amended in step 7a). If it disappears too, we need another source for the audio, or another dataset.
- **CI gets heavier:** six more libraries to build on both platforms, and a nightly evaluation.

## Alternatives considered

- **`ks-library` starting its own workers:** standalone and simpler. But two places would start workers, nothing could hold library work back while a deck plays, and the UI would inherit that in Phase 3.
- **The supervisor owning the database:** it links only the standard library (ADR 0002).
- **A dedicated database process:** deferred, as in ADR 0002.
- **A fixed pool, or pausing library work while a deck plays:** the first competes with the set; the second makes a DJ wait while preparing between sets.
- **Path, size, and modification time as identity:** a moved file would lose its analysis.
- **A hash of the whole file:** every tag edit would mean analyzing again.
- **An acoustic fingerprint (Chromaprint) as identity:** fuzzy, slower (it decodes), and its matches can't carry grid or cue positions across encodes (section 4).
- **BLAKE3:** a cryptographic hash buys nothing against a user's own files, and is slower.
- **A `watch` command in Phase 2:** code that Phase 3 would move into the UI. Linux's per-user limit on inotify watches can also be reached by a large library.
- **Waveform summaries in the database:** a database of many gigabytes, copied at every start.
- **A variable grid now:** more to evaluate and to edit, before any UI can show it.
- **Synthetic tracks only, or GiantSteps only:** the first says little about real music; with the second, every pull request would depend on a download.
- **Ballroom and older tempo datasets:** mostly not dance music.
