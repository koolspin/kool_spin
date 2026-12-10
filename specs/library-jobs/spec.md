# Feature: Library jobs through the supervisor (step 3b)

- **Status:** Approved by the maintainer on 2026-12-09. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 3b (ADR 0004 §11, step 3)
- **Built by:** interactive

## Goal

Connect the read job of step 3a to its client. `ks-library` opens a file and passes the supervisor its descriptor; the supervisor queues the job, starts a low-priority `ks-worker` for it when the pool has room, and passes the result back. A worker that crashes, hangs, or refuses its file ends that job only. `ks-library read <file>...` prints what the worker found. The deck loads, the engine, and the music never wait for any of it.

## Context

- **ADRs that apply:**
  - **ADR 0004 §2:** `ks-library` asks the supervisor for a job, the supervisor queues it, starts a worker, and passes the result back. A worker that crashes, hangs, or refuses a file ends that job only, and `ks-library` is told, so that it can flag the file (step 4).
  - **ADR 0004 §3:** library jobs have their own queue, and a deck load always starts first. At most half the logical cores run library jobs, and never more than 4; at most 1 does while any deck plays. A job already running when a deck starts finishes. `--library-workers <n>` sets the first limit.
  - **ADR 0003 §6:** the supervisor is the hub, and is single-threaded: nothing here may block its loop, which also watches the engine for hangs.
  - **ADR 0002:** the supervisor links only the standard library. Workers are disposable.
- **What exists:**
  - **The read job** (`specs/read-job/spec.md`): `ks-worker --library` takes one `ReadFile`, with the file's descriptor, and answers `FileRead` or an `Error`. It answers `Ping` while it waits for the job. Both messages already exist, are fuzzed, and are used here unchanged between client and supervisor: this step adds no message type.
  - **The supervisor's loads** (`specs/track-loading/spec.md` requirements 11 to 20): starting a worker with its socket and log segment, reading its messages and log, reaping it, and stopping it.
  - **`ks::client::Session`** (`specs/ks-play/spec.md`): one request at a time, each waiting for its answer.
  - **Log files stop at 16 MiB** (`specs/logs/spec.md` requirement 8), and drop every later line. A scan of 100,000 files that logged each job would fill `kool_spin.log`, and the lines about a later crash would be lost.
- **The maintainer's design choices** (2026-12-07): `ks-library` passes an open descriptor, and the supervisor never opens library files; a client's queued jobs are capped; `ks-library read` is a diagnostic that prints tags, facts, and hash, and doesn't touch the database.
- **The API exists before the code:** as in the earlier steps, the acceptance tests compile against headers whose bodies are stubs until this spec and the tests are approved.

## Requirements

### Asking for a job

1. **`ReadFile` from a client:** after `Hello`, the supervisor also takes `ReadFile`. It checks, in order, and answers at once:
   1. while stopping: `Error` `NotSupported`, as for a `LoadFile`;
   2. if the descriptor isn't open for reading only (`fcntl(F_GETFL)`): `Error` `Refused`. A worker, which runs parsers on outside input, never gets a descriptor it could write the music through;
   3. if the client already has `kMaxClientLibraryJobs` (16) jobs that haven't been answered, or all clients together have `kMaxLibraryJobs` (64): `Error` `Unavailable`.

   Otherwise the job joins the end of the one queue, with the next job number (from 1, increasing through the session). 16 of the largest `FileRead`s fit in half of what a connection queues (`kMaxQueuedBytes`), so a client that stays within the cap is never dropped for reading its answers late. 64 descriptors fit within macOS's default limit of 256.
2. **The supervisor doesn't touch the file:** it makes no system call on the descriptor that could reach the file system, not even `fstat()`, since a stalled network drive would stop its loop. The worker finds out whether it's a regular file. The supervisor closes its descriptor as soon as it has sent it to the worker.
3. **One answer:** each `ReadFile` the supervisor takes gets exactly one answer, with its request ID, in whatever order jobs finish:

   | Answer | Meaning | When |
   |---|---|---|
   | `FileRead` | The result | The worker sent one that `decode()` accepts |
   | `Error` `Refused` | This file can't be read: asking again won't help until the file changes | The worker refused it, crashed on it, sent something invalid, or ran out of time |
   | `Error` `Unavailable` | Nothing is known about the file: ask again later | The caps, a worker that couldn't start or was told to stop (requirement 9), or the drive failing (requirement 12) |
   | `Error` `NotSupported` | `kool_spin` is stopping | Requirement 10 |

   Step 4 flags a file on `Refused`, and on nothing else.
4. **A client that leaves** takes its jobs with it: its queued jobs are dropped, with their descriptors, and its running workers get `SIGTERM`. A load carries on without its client, because a deck gets its track; nobody else wants these results.

### The pool

5. **Its size:** `--library-workers <n>`, from 1 to 16, is the most library workers that run at once while no deck plays. The default is half the online logical cores (`sysconf(_SC_NPROCESSORS_ONLN)`), at least 1 and at most 4. A value out of range, or not a number, and a repeated option, are usage errors.
6. **Starting jobs:** on every pass of its loop, after everything else, the supervisor starts queued jobs, oldest first, while fewer library workers are running than the limit:
   - **0** while the engine restarts (from its exit until the restart is settled), and while stopping;
   - **1** while any deck plays, as the engine's state shows it. State that can't be read counts as playing;
   - **the pool's size** otherwise.

   A worker counts from when it's started until it's reaped, whether or not its job has been answered. A lower limit stops no worker that is already running. The loop runs at least every 100 ms while an engine does, so the pool grows again that soon after the last deck stops.
7. **Deck loads never wait for library work:** library workers don't count towards `kMaxWorkers`, and loads don't count towards the pool.

### Running a job

8. **The worker** is started as for a load, with its own socket and log segment, and `--library`. The supervisor sends it a `Ping`, then `ReadFile` with the file. If the segment, the socket pair, or the process can't be created, the answer is `Error` `Unavailable`.
9. **How it ends:**
   - **`FileRead`:** passed to the client, with the client's request ID.
   - **`Error` `Refused` or `Unavailable`:** passed to the client, with its code and text.
   - **Anything invalid** (a bad frame, a message that doesn't decode, or any other `Error`): the answer is `Error` `Refused`, and the worker is killed with `SIGKILL`. A `Pong` is expected, a `Ping` is answered, and any other valid message is answered `NotSupported`, as for a load's worker.
   - **The worker ends without an answer:** the supervisor first reads what is unread on its connection, as for a load. If there's still no answer, then: if its `Pong` had arrived, it had started properly and the file brought it down, so the answer is `Error` `Refused`, saying how it ended; if not, it never got as far as the file, so the answer is `Error` `Unavailable`. Without that difference, a `ks-worker` that can't run at all (a broken install) would flag every file in the library. A worker that exits with status 0 is `Unavailable` too, `Pong` or not: it does that without an answer only when it's told to stop, or loses its connection. Otherwise, logging out during a scan, when the system may stop the workers just before the supervisor, would flag good files.
   - **Too long:** a job that has run for `kLibraryJobTimeout` (5 minutes) is answered `Error` `Refused`, saying so, and its worker is killed with `SIGKILL`. A worker hung inside a parser doesn't see `SIGTERM`.

   The time a job has run is counted by the supervisor's loop: each pass adds the time since the last one, and at most 1 s. So a laptop that sleeps during a scan, where macOS's clock runs on, doesn't time out its jobs when it wakes. `--library-job-timeout <ms>`, from 1 to 3,600,000, replaces the 5 minutes, for tests.
10. **Stopping:** when the supervisor starts stopping, it answers every unanswered `ReadFile` with `Error` `NotSupported`, drops the queue, and sends every library worker `SIGTERM`. From then on they are waited for, and killed at the deadline, with the loads' workers (`specs/track-loading/spec.md` requirement 18): `Done` comes only once they have all ended, and none outlives the supervisor, whatever it exits for.
11. **An engine restart** doesn't touch library jobs: those running carry on, and those queued wait (requirement 6).

### The worker

12. **A failing drive isn't the file's fault:** `ks-worker` answers `Error` `Unavailable`, instead of `Refused`, when reading the file itself failed: when any read of the file or of its size, for the hash or for the tags, returned an error other than `EINVAL`, which `FdSource` gives for something that isn't a regular file. This holds even if the hash was read and only the tags weren't, since they'd be stored as empty. It's also the answer when the worker can't duplicate the descriptor. A file that is readable but damaged is still `Refused`. Its log line is a warning containing `can't read the file now: `, and the error's text. This amends `specs/read-job/spec.md` requirement 17; `read_identity()` and `read_tags()` don't change. The job's work, from its two `Source`s to its `FileRead` or `Error`, becomes a function of its own in `<ks/worker_app/read.h>`, so that a test can give it sources that fail.

### Logs

13. **Successful jobs leave no line of their own.** `kool_spin.log` gets:
    - **info,** at start: `library jobs: up to <n> at once`;
    - **info,** when the last job has been answered and none is queued: `library jobs: <r> read, <f> refused, <u> unavailable`, counted since the last such line;
    - **warning,** for a job whose worker crashed, sent something invalid, ran out of time, or couldn't start: `library job <n> for client '<name>' failed: <why>`, with the file's path, if the system gives one for the descriptor without reading the file system (`/proc/self/fd` on Linux, `F_GETPATH` on macOS), looked up before the descriptor is closed. How a worker was killed reads `ks-worker was killed by signal <s>`.

    A worker's own refusal, and a request refused by requirement 1, are the client's to report, and aren't logged.
14. **`ks-worker.log`** gets a library worker's warnings and errors, each with `library job <n>: ` before its text, and not its info lines.
15. **A limit on failures:** after 1,000 library jobs in a session have had a line in either file, one warning in `kool_spin.log` says that later ones aren't logged, and they aren't. The summary line of requirement 13 still is.

### The client library

16. **`ks::client::Session`** gets two calls, so that a client can keep several jobs going:
    - **`start_read(int file)`** sends `ReadFile` with a duplicate of `file`, and returns its request ID without waiting for the answer;
    - **`next_read(timeout)`** returns the next answer to any `start_read()`, in the order they arrive: the request ID, and the `FileRead` or the `Error`. It's a `Timeout` error if none comes in time, and an `InvalidArgument` error if none is owed.

    Answers that arrive during another request, such as a `ping()`, are kept for `next_read()`. Every other call works as before while reads are waiting. When the connection is lost, answers already received are still returned, and then the error.

### `ks-library read`

17. **`ks-library [--runtime-dir <dir>] read <file>...`** takes one or more files. `--runtime-dir` is the directory that holds `supervisor.sock`, with `ks-play`'s default. It neither opens nor creates the library folder or the database. `--library-dir` with `read`, `--runtime-dir` with any other command, either without a value or twice, no file, and an empty path are usage errors.
18. **What it does:** it connects to `kool_spin` as `ks-library`, opens each file read-only (with `O_NONBLOCK`, so that a FIFO can't block it), checks that it's a regular file, and asks for it to be read, keeping at most `kMaxClientLibraryJobs` asked for at once, and opening each file only when its turn comes. A file's name needn't be valid UTF-8: only its descriptor is sent.
19. **Output:** for each file read, in the order given, as soon as the files before it are done:

    ```
    /music/Artist - Title.flac
      hash: 0f3c9a…  (32 hexadecimal digits, the high half first)
      audio: flac, 44100 Hz, 2 channels, 13230000 frames (5:00.000)
      title: Title
      artist: Artist
    ```

    The path is as given on the command line. A file with one channel has `1 channel`. The length is in minutes, seconds, and milliseconds, rounded to the nearest millisecond; minutes go past 59. The tags come in `TagField`'s order, named `title`, `artist`, `album`, `album artist`, `genre`, `comment`, `composer`, `remixer`, `label`, `grouping`, `year`, `track number`, `bpm`, and `key`, without those that are empty. Control characters are printed as `\xNN`, as in its error lines, so every value is one line.
20. **Failures:** a file that can't be opened, isn't a regular file, or gets an `Error` has one line on standard error, `ks-library: <path>: <why>`, and the others are still read. The exit status is 0 if every file was read, and 1 otherwise. If `kool_spin` can't be reached, or the connection is lost, one line says so, and the status is 1.
21. **A `kool_spin` that stops answering:** jobs can wait in the queue for as long as it takes, so `ks-library` has no limit of its own. Instead, whenever 10 s pass without an answer, it sends a `Ping`, and fails if no `Pong` comes within 5 s.

### The documents

22. **ADR 0004** changes with this step:
    - **§2:** `ks-library` asks for a job on a file it has opened, and passes its descriptor, rather than naming the file. A file is flagged when the job is `Refused`: a worker that refused it, crashed on it, or ran out of time. A drive that fails, or a worker that can't start, doesn't flag it.
    - **§3:** no library job starts while the engine restarts.
23. **`CLAUDE.md`'s status** records steps 3a and 3b.

## Acceptance criteria

The tests are in `tests/acceptance/library-jobs/`. They follow `specs/processes/spec.md`'s rules for tests and `docs/process.md`'s: separate runtime, state, and log directories, the null backend, events rather than sleeps, and no process outliving its test.

**The fake library worker:** a helper program, `ks_fake_library_worker`, given to `kool_spin` with `--worker`. Without `--library`, it becomes the real `ks-worker` (`execv()`), so that a test can load and play real tracks beside fake library jobs. With it, what it does comes from the file it's asked to read, a text file: which marker file it creates when it has the job, holding its process ID; which file it waits for before it goes on; and how it ends: an answer with a given title, a refusal, a crash after its `Pong` or before it, an invalid message, or a hang that only `SIGKILL` ends. A "held" job below is one that waits for a file that the test hasn't created yet.

The supervisor (`supervisor_test.cpp`):

- [ ] `[auto]` **A read:** with the real worker, a `ReadFile` of a tagged FLAC is answered with the `FileRead` that `read_identity()` and `read_tags()` give in the test's own process. 16 sent together are each answered once, with their own request IDs. (test: "Library jobs: reading files")
- [ ] `[auto]` **What's refused at once:** a descriptor open for reading and writing gets `Refused`; a `ReadFile` before `Hello` closes the connection; with the real worker, a directory, a pipe, and a text file get `Refused`, and the client stays connected. (test: "Library jobs: what is refused")
- [ ] `[auto]` **The caps:** with held jobs, a client's 17th `ReadFile` gets `Unavailable`, and its 16 others are answered once let go; four clients with 16 each make a fifth client's first `Unavailable`. Once one job has been answered, another is taken. (test: "Library jobs: the caps")
- [ ] `[auto]` **The pool:** with `--library-workers 3` and 8 held jobs, exactly 3 markers appear, and no more for 500 ms; each job let go starts exactly one more, in the order they were asked for. (test: "Library jobs: the pool")
- [ ] `[auto]` **While a deck plays:** with `--library-workers 3`, a real track playing, and 4 held jobs, 1 runs. When the deck is paused, 3 do. When it plays again, those 3 carry on, and as they're let go one by one, the 4th starts only once none is left. (test: "Library jobs: one while a deck plays")
- [ ] `[auto]` **Loads don't wait:** with the pool full of held jobs, and more queued, four files load on the four decks, and play. (test: "Library jobs: deck loads never wait")
- [ ] `[auto]` **A crash:** a worker that kills itself with `SIGSEGV` after its `Pong` gets its client `Refused`, with the signal in the text; one that dies before its `Pong`, `Unavailable`. The jobs queued behind them are read, a playing deck's heartbeat and position keep advancing, and `kool_spin.log` has `library job <n>` and `ks-worker was killed by signal 11`, with the file's path. An executable that exits at once, given as `--worker`, gets every job `Unavailable`. (test: "Library jobs: a worker that crashes")
- [ ] `[auto]` **Told to stop:** a worker with a held job, sent `SIGTERM` by the test, exits with status 0, and its client gets `Unavailable`. (test: "Library jobs: a worker that is told to stop")
- [ ] `[auto]` **An answer just before the worker exits:** on Linux, with `kool_spin` stopped by `SIGSTOP` until a worker has answered and exited, and then continued, the client gets the `FileRead`. (test: "Library jobs: an answer just before the worker exits")
- [ ] `[auto]` **Invalid messages:** a worker that sends a bad frame, and one that sends a `FileRead` with a rate of 0, get their clients `Refused`, and are gone. (test: "Library jobs: a worker that sends nonsense")
- [ ] `[auto]` **A hang:** with `--library-workers 1` and `--library-job-timeout 3000`, which leaves a busy machine time for the job behind it, a hung worker that ignores `SIGTERM` is killed, its client gets `Refused`, and the job behind it is read. (test: "Library jobs: a worker that hangs")
- [ ] `[auto]` **Sleeping isn't hanging:** with `--library-job-timeout 5000` and one held job, `kool_spin` is stopped with `SIGSTOP` for 6 s and continued, and the job is then let go: it's answered with `FileRead`. (test: "Library jobs: time asleep doesn't count")
- [ ] `[auto]` **A client that leaves:** a client with 2 held jobs running and 5 queued closes its connection: the 2 workers end, none of the 5 ever starts, and another client's job is read. `kool_spin`'s descriptor count returns to what it was. (test: "Library jobs: a client that leaves")
- [ ] `[auto]` **Stopping:** with jobs running and queued, one of them hung and ignoring `SIGTERM`, a `Stop` gets every `ReadFile` `NotSupported`, then `Done`; `kool_spin` exits with status 0 within 3 s, and every worker is gone. (test: "Library jobs: stopping")
- [ ] `[auto]` **An engine restart:** the engine is killed with `SIGKILL` while a job is held and others are queued: after the restart, every one of them is answered with `FileRead`. (test: "Library jobs: an engine restart")
- [ ] `[auto]` **The logs:** after 50 jobs that succeed, `kool_spin.log`'s summaries add up to 50 read, and neither it nor `ks-worker.log` has a line with `library job ` and a number. (test: "Library jobs: successful jobs aren't logged")
- [ ] `[auto]` **Usage:** `--library-workers` and `--library-job-timeout` with 0, one more than the most, `x`, no value, and given twice exit with status 2. (test: "Library jobs: usage")

The worker (`worker_test.cpp`):

- [ ] `[auto]` **A failing drive:** through `<ks/worker_app/read.h>`, with a source that fails with `EIO` while the file is opened, halfway through the hash, and only while the tags are read, the result is `Unavailable` each time; a text file, and a source that gives `EINVAL`, are still `Refused`. The worker process, given a descriptor open only for writing, which it can't read, answers `Unavailable`, and its log has `can't read the file now: `. (test: "Worker: a drive that fails")

The client library (`session_test.cpp`):

- [ ] `[auto]` **Several reads:** three `start_read()`s, whose jobs are let go in another order, come back from `next_read()` in the order they were let go, with their request IDs. A `ping()` and a `load_file()` in between work, and lose no answer. `next_read()` with none owed is `InvalidArgument`, and with one held, `Timeout`, after which the answer still comes. When `kool_spin` is killed, `next_read()` gives `Closed`. (test: "Session: reading files")

`ks-library read` (`read_test.cpp`):

- [ ] `[auto]` **Reading:** for a tagged copy of each fixture of `specs/read-job/spec.md`, in one command, standard output is exactly what requirement 19 says, in the order given, with status 0; a tag with a newline prints `\x0A`. On Linux, a file whose name isn't valid UTF-8 is read. No library folder is created. (test: "ks-library read: tags facts and hash")
- [ ] `[auto]` **Many files:** 100 files are read in one command, more than may be asked for at once, and printed in order. (test: "ks-library read: many files")
- [ ] `[auto]` **Failures:** between two good files, a missing file, a directory, a FIFO, and a text file each have their line on standard error, the good ones are printed, and the status is 1. With no `kool_spin`, and with one killed while a job is held, it says so, with status 1. With `kool_spin` stopped by `SIGSTOP`, it fails within 20 s. (test: "ks-library read: failures")
- [ ] `[auto]` **Usage:** each usage error of requirement 17 exits with status 2, a line starting `ks-library: `, and nothing on standard output. (test: "ks-library read: usage")
- [ ] `[auto]` **Fuzzed:** `ks_library_args_fuzz` reaches the new command, and still runs clean under the `fuzz` preset. (fuzz target: `ks_library_args_fuzz`)

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, unchanged, except that `ks_library_args_fuzz` also accepts the new command.
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [ ] `[manual]` **Real music,** on Linux and macOS: `ks-library read` on a folder of the maintainer's own files, in each format they have, shows the tags their tagger shows. After some are retagged, renamed, and moved, their hashes are the same.
- [ ] `[manual]` **While playing,** on the Inpulse 500: `ks-library read` on several hundred files while a deck plays causes no audible fault, and `late_blocks` in `ks-play status` doesn't rise.

Covered by unit tests, not through processes: that no job starts while the engine restarts (requirement 6), the default pool size for 1 to 64 cores (requirement 5), and the limit on logged failures (requirement 15).

## Out of scope

- **The database, flags, and scanning:** step 4. It uses `start_read()` and `next_read()`, and decides how often to ask again after `Unavailable`.
- **Analysis jobs,** their timeout, and the shared-memory segment for bulk results: step 6.
- **Waiting a while after a deck stops** before the pool grows, and throttling library workers' disk access: step 8's full-load check says whether either is needed.
- **Sharing the pool fairly between clients:** the queue is first come, first served, and the caps bound the wait.
- **Keeping the machine awake during a scan:** only a loaded deck does that.

## Open questions

None. The maintainer approved these on 2026-12-09, with the spec:

1. **`ks-library read` takes several files** (requirement 17). It puts the pool to real use before step 4, makes the manual checks practical, and gives step 4 a tested `start_read()` and `next_read()`.
2. **A failing drive is `Unavailable`** (requirement 12), which amends step 3a's spec. Otherwise, unplugging a drive during a scan would flag good files, and they'd stay flagged, since the files themselves don't change.
3. **A read job has 5 minutes** (requirement 9), which allows a 1.2 GB WAV at 4 MB/s. During a set, a hung worker holds up the rest of the scan for that long, once for each such file.
4. **The numbers:** 16 jobs a client, 64 in all, and `--library-workers` up to 16 (requirements 1 and 5).
5. **The logs hold only failures and a summary** (requirements 13 to 15), not a line for each job, as loads have.
