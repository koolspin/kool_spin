# kool_spin: notes for AI agents

Open-source DJ application, GPL-3.0-or-later. C++23, CMake, vcpkg, Qt 6 Quick, miniaudio. It runs as several processes so the music keeps playing when any part fails.

- Decisions: `docs/adr/`. ADR 0001 covers the stack; ADR 0002 covers reliability and the process model; ADR 0003 covers engine threading, IPC, and memory; ADR 0004 covers the library and analysis. Read them before adding a dependency, crossing a process boundary, or changing the audio thread or shared memory.
- Plan and exit criteria: `docs/roadmap.md`.
- How features get built (specs, acceptance tests, build loops): `docs/process.md`.

## Protected paths

`tools/loop/protected-paths` lists files that define "done", the checks themselves, and decisions the maintainer owns: acceptance and guardrail tests, build and lint configuration, `vcpkg.json`, this file, the ADRs, approved specs, the loop machinery, and CI. Build loops can't edit them. Any pull request that changes one needs the maintainer's `protected-paths-approved` label. In an interactive session, change them only when the maintainer asks.

## Status

Phase 0 is complete (2026-11-09). It delivered the build, the checks and guardrails, CI on Linux and macOS, and the build-loop workflow, proven on its first feature (`ks-tone` options).

Phase 1, the headless engine and process model, is split in two by ADR 0003. Phase 1a, the engine as a library in one process, is complete (2026-11-14). It delivered the shared-memory primitives, the render core and its drivers with device loss, the output safety stage, the deck, the mixer, commands in and state out, the resume state, miniaudio devices, and the development harness (`ks-harness`), soaked for an hour and cable-pulled on the Inpulse 500.

Phase 1b, separate processes (supervisor, engine, decode worker, and the `ks-play` client) and crash recovery, is complete (2026-12-05). It delivered the shared-memory segments, the socket protocol, `kool_spin` starting `ks-engine` and welcoming clients, the clients' command rings, per-process logs, the audio thread's events in the engine's log, the decode worker, loading tracks through the supervisor into the engine, and `ks-play`, the command-line client (with `ks::client`, unloading decks, and decode results); restarting the engine when it ends, with a crash-loop guard and a recording segment for chaos tests; hang detection (the supervisor kills an engine whose heartbeat stops for 500 ms, and reports one whose control thread stops answering pings); the supervisor crash (the engine plays on, clients keep their rings, and a relaunch offers to stop the engine, with a prompt or `--stop-previous`); the state folder (a second, best-effort lock for the supervisor and the engine, so that a relaunch finds an orphan whose runtime directory changed); writing the session journal (the supervisor's record of the decks and the mixer, in the state folder, kept up to date atomically by a writer thread, and fuzzed); restoring the session at launch, paused (entries that can't be restored are carried to the next launch); the health checks (the engine raises its device thread to real-time priority, locks its memory and its tracks, checks priority, memory locking, the power profile and source, and render load once a second, logs what fails, and `ks-play health` prints it); and keeping the machine awake (while a deck is loaded, the supervisor runs `systemd-inhibit` or `caffeinate` around a `cat` on a pipe the engine also holds, so the block outlives a supervisor crash). Its manual checks (pulling the USB drive that holds a playing track, a one-hour soak through `ks-play`, restoring after a reboot, and a hang and a supervisor crash on the Inpulse 500) passed on Linux and macOS.

Phase 2, the library and analysis, is under way. ADR 0004 decides its design, and its §11 lists the steps; step 0 is the ADR itself. Step 1 added the dependencies: SQLite with FTS5, SQLiteCpp, TagLib, libebur128, and xxHash from vcpkg, and qm-dsp's beat tracker vendored in `third_party/qm-dsp` (`ks::qm_dsp`), each with a smoke test in `tests/deps/`. Step 2, the library core, added `ks::library` and `ks-library`. `ks::library` keeps `library.db` in a private library folder behind a writer's lock, refuses a database that isn't ours or is newer than the program, migrates it with numbered migrations, and backs it up with `VACUUM INTO`, daily and before every migration, keeping five. `ks-library folder add|remove|list` manages the music folders, which are schema version 1's only table. Step 3, library jobs, came in two parts. Step 3a taught `ks-worker --library` to read a file: its tags through `ks::tags` (TagLib), and an XXH3-128 hash of its compressed audio packets, which identifies the track, at nice 10. Step 3b connected it: `ks-library` passes an open descriptor to the supervisor, which queues the job and runs it in a pool of workers (`--library-workers`; one while a deck plays, none while the engine restarts) that deck loads never wait for. `Refused` means that the file is at fault, and is the only answer that will flag it; `Unavailable` means that nothing is known about it yet. `ks-library read <file>...` prints what a worker finds, without touching the database. The hash leaves out ID3v1 and APEv2 tags at the end of a file (`kAudioHashVersion` 2), which FFmpeg would otherwise put in the last packet. Before step 4 stores any hash, `ks-hash-check`, a developer's tool outside the process model, checks it on real music: `retag` retags copies of every file in a folder with TagLib, and `compare` checks two folders, after other software has retagged one; both report each file whose hash changed, where its packets differ, and the tags and bytes around its audio. Step 4, the scanner, added schema version 2 (`files`, a row for each music file's path, and `tracks`, a row for each audio hash) and `ks-library scan [--full] [<folder>...]`. The scan walks each music folder through descriptors (`openat` with `O_NOFOLLOW`, `fdopendir`, and `fstatat`), never by full path. It doesn't open a file whose size, modification time, and status-change time are unchanged, and it asks `kool_spin`'s workers to read the rest, up to 16 at a time, committing in batches of 500 files or every 2 s, so a killed scan loses little. An unavailable file is retried twice and then left for the next scan. A missing file whose audio turns up at a new path keeps its row; a file that has gone is marked missing; an offline folder is left as it was. A name that isn't valid UTF-8 or has a control character is skipped and reported, as is a full path longer than `PATH_MAX` less one (4,095 bytes on Linux, 1,023 on macOS). Under `tsan`, `ks::library` suppresses reports on SQLite's lock-free WAL index header (`src/library/tsan_suppressions.cpp`), which SQLite says are false positives. Step 5, search, added schema version 3: `files_search`, an external-content FTS5 index over each file's title, artist, album, genre, comment, remixer, label, and path in its music folder, which triggers on `files` keep in step, and `files_by_order`, an index in the results' order. `search()` (`<ks/library/search.h>`) and `ks-library search [--limit <n>] [<word>...]` take words, quoted phrases, and field filters (`artist:daft`). Our own parser checks a query (UTF-8, at most 1,024 bytes, through the public `query_problem()`), tokenizes it with the index's own `unicode61` tokenizer, and rebuilds it as a `MATCH` expression in which every token is quoted, so no query reaches FTS5 as its syntax; each term's last token is a prefix, and terms are combined with AND. Results are present files that were read, by artist and then title (empty last, ASCII case ignored), then music folder and path, not ranked, 200 by default and at most 1,000. A count of the matches picks one of two plans, each pinned to its index: above 3,000 matches, or with no words, it walks `files_by_order`; otherwise it starts from the matches and sorts them. `SearchResults::steps` counts the virtual machine's steps, so CI checks that a search uses the index; the `[hardware]` tier times it over a generated library of 100,000 files (`tests/acceptance/search/generator.h`, deterministic): 8.8 ms at p95 on the Linux desktop and 5.6 ms on the MacBook, against 20 ms. SQLiteCpp can't bind a pointer and keeps its `sqlite3_stmt` private, so finding the tokenizer and counting steps go through SQLite's own API (`src/library/rows.h`). Step 6, analysis, comes in two parts. Step 6a, the analysis job, added `ks::analysis` (the `Analyzer`, workers only, on qm-dsp and libebur128) beside `ks::analysis_results` (what it finds, grids and folding, and the analyzers' versions, with no dependencies, for `ks::client` and `ks-library`). One pass over a track's decoded samples, in blocks of any size with bit-identical results, finds qm-dsp's beats (kept only where the detection function shows music: the tracker otherwise finds beats in silence), fits a constant grid to the longest run of beats that keep to the period, measures loudness, and makes a 3-band waveform (Linkwitz-Riley crossovers at 250 Hz and 4 kHz, one byte per band per `rate / 100` frames). The worker reports the grid as found; whoever shows or stores it folds it into a range, by default 60 to 175 BPM. `ks-worker --library` takes `Analyze` (type 33, the file and an analysis segment), decodes through `Decoder::open_hashing()`, which also gives the file's audio hash, writes the beats and waveform into the segment, and answers `Analyzed` (34). The supervisor creates the segment (`SegmentKind::Analysis`), queues `AnalyzeFile` (32) with reads in the same pool and caps, allows 20 minutes, and passes `FileAnalyzed` (35) and the segment on only once the worker has been reaped. `ks::client::read_analysis()` copies and checks what a worker wrote, and `ks-library analyze-file [--beats] [--waveform] <file>...` prints it, without touching the database. Update this section as steps land.

## Build and test

Needs `VCPKG_ROOT` set to a vcpkg checkout. On Linux, Clang 21 is picked automatically (`cmake/KsToolchain.cmake`).

- Configure, build, and test: `cmake --workflow --preset <preset>`. Presets: `debug`, `release`, `asan`, `tsan`, `rtsan`, `fuzz` (the last two Linux only).
- Step by step: `cmake --preset debug`, `cmake --build --preset debug`, `ctest --preset debug`.
- Formatting and clang-tidy: `tools/lint.sh` (reads `build/debug/compile_commands.json`, so configure `debug` first). `tools/lint.sh --fix` applies formatting fixes.

Before committing: the `debug`, `asan`, and `rtsan` workflows pass, and `tools/lint.sh` is clean. Warnings are errors. On a feature branch whose acceptance tests aren't all passing yet, run `ctest --preset <preset> -LE acceptance` instead of the full workflow (see `docs/process.md`).

In a build loop on Linux, Claude Code's sandbox blocks Unix sockets, so every test that starts `kool_spin` fails there, before it checks anything: `can't open the supervisor socket: Operation not permitted`. Some fail instead waiting for `supervisor.sock` to appear, with no such line, so search `LastTest.log` for both when sorting failures. That isn't the loop's to fix. Write `BLOCKED.md` saying so rather than retrying; the maintainer runs those tests outside the sandbox.

Tests that measure speed are tagged `[hardware]` and skip themselves except under `tools/hardware.sh <machine>`, which runs them on the maintainer's reference machines and records the results in `docs/hardware/`. CI's tests count work rather than timing it, and their deadlines only catch hangs (`docs/process.md`, "Timing: CI and the hardware tier").

CI (`.github/workflows/ci.yml`) runs every preset on Linux, `debug`/`release`/`asan`/`tsan` on macOS arm64, and lint, on every pull request and on pushes to `main`. Every night, its stress jobs run every test on `main` ten times, on Linux `tsan` and macOS `release`. `tools/ci-flakes.sh` groups CI's failures by test. The LLVM version is pinned in three places that must agree: `cmake/KsToolchain.cmake`, `tools/lint.sh`, and `ci.yml`. vcpkg is pinned by `builtin-baseline` in `vcpkg.json`; CI checks out exactly that commit.

macOS `tsan` doesn't report data races in struct copies, by assignment or `memcpy`, only in scalar accesses, so Linux `tsan` is the check for data races.

## Code conventions

- Types, enumerators, and template parameters are `CamelCase`. Functions, variables, and namespaces are `snake_case`. Private and protected members end in `_`. Constants are `kCamelCase`. Macros are `KS_UPPER_CASE`. clang-tidy enforces all of these.
- clang-tidy rejects indexing an array (`std::array` or built-in) with an index that isn't a constant expression. Index through a span instead (`std::span{array}[i]`), or loop with a range-for.
- Everything lives in namespace `ks`. Public headers go in `src/<lib>/include/ks/<lib>/` and are included as `<ks/<lib>/<name>.h>`.
- Out-of-line definitions repeat `noexcept KS_NONBLOCKING`: the attribute is part of the function's type, and the build fails if a definition doesn't match its declaration.
- Executables live in `src/apps/<app>/`, split into a library (everything except argument handling, so tests can use it) and a thin `main.cpp`. `ks-tone` is a standalone diagnostic tool, outside the process model.
- `third_party/` compiles third-party code that vcpkg ships as headers only (miniaudio) or doesn't ship at all (qm-dsp, vendored, with the upstream commit in its `README.kool_spin.md`). It isn't linted and doesn't use `ks::warnings`.
- Code must also compile on macOS with AppleClang 17 and its libc++. Build loops only build on Linux, so macOS problems surface only in CI. Known gaps in that libc++: no floating-point `std::from_chars` (parse with a strict syntax check, then `std::strtod`; integer `std::from_chars` is fine), and no `std::jthread` (use a `std::thread` and join it). The 64-bit integer types differ too: on Linux, `std::uint64_t` and `std::size_t` are both `unsigned long`, but on macOS `std::uint64_t` is `unsigned long long`. A template that deduces one type from both, such as `std::min` or `std::max`, doesn't compile there, so name the type (`std::min<std::uint64_t>(a, b)`).
- Every source file starts with `// SPDX-License-Identifier: GPL-3.0-or-later`.
- Tests: `<name>_test.cpp`, registered with `ks_add_test()` in `tests/CMakeLists.txt`.
- `tests/guardrails/` holds tests proving that the checks themselves work (for example, that RealtimeSanitizer reports an allocation in a `KS_NONBLOCKING` function). Never weaken, skip, or delete them.

## Processes

| Process | Role | Allowed dependencies |
|---|---|---|
| Supervisor | Starts and restarts the others; owns shared memory; writes the session journal | Standard library only |
| Engine | Audio I/O, decks, mixer, output safety stage, MIDI, controller scripts | miniaudio, libremidi, QuickJS-ng |
| UI | Qt Quick interface; hosts the library database | Qt, SQLite, SQLiteCpp |
| Library (`ks-library`) | Owns the library database until the UI exists (Phase 2); a client of the supervisor | SQLite, SQLiteCpp |
| Workers | Decoding, tags, audio hashing, analysis | FFmpeg, TagLib, qm-dsp, libebur128, xxHash |

- Never add a dependency to the engine or supervisor without updating ADR 0002.
- Never put a process boundary inside the per-buffer audio path.
- Never make the engine wait on another process.
- The supervisor is the hub: every socket connects to it, and it creates every shared-memory segment and passes it on as a file descriptor. The engine's only socket is to the supervisor (ADR 0003).

## Real-time rules (non-negotiable)

Code reachable from the audio callback must not:

- Allocate or free memory: no `new`/`delete`, `malloc`, container growth, `std::string` building, allocating `std::function`, or releasing the last reference of a `shared_ptr`.
- Lock a mutex, wait on a condition variable, or call anything that might, including logging.
- Do I/O or make system calls: files, network, console, sleep.
- Throw exceptions.
- Call into Qt, SQLite, FFmpeg, or the JS engine.
- Trust data read from shared memory: other processes write it. Copy a value into private memory, validate it (indices, lengths, enum values, ranges), and use only the copy; never read a shared field twice expecting the same value. Take a segment's size from the engine's own mapping, never from a header another process wrote. Write a range check on a real as `x >= lo && x <= hi`, so that NaN fails it; a negated comparison such as `!(x < lo)` lets NaN through.

Mark audio-thread entry points and every function they call `noexcept KS_NONBLOCKING`, from `<ks/core/realtime.h>` (it expands to `[[clang::nonblocking]]`; the build fails if such a function allocates, blocks, or calls an unmarked function). The `rtsan` preset must stay clean. Never suppress a RealtimeSanitizer or function-effect diagnostic without the maintainer's approval.

Under RealtimeSanitizer, a signal handler that interrupts a `KS_NONBLOCKING` function runs as real-time code, even in a process with no audio thread, so its `write()` to a self-pipe is reported. A process that handles signals blocks them with `pthread_sigmask` while it calls `KS_NONBLOCKING` code, such as the shared-memory readers (`SignalsBlocked` in `src/apps/supervisor/run.cpp`), and keeps them blocked on the audio thread. `ks-engine` installs no handlers at all: before any thread starts, it blocks its stop signals, so every thread inherits the mask, and its control thread takes them with `sigpending()` and `sigwait()`.

Talk to the audio thread through lock-free SPSC rings (commands in) and seqlocks (state out), both in shared memory. Commands carry absolute values ("rate 1.02", not "rate up"), so replaying one is harmless. Objects reach the audio thread through a give ring and leave through a retire ring, which the engine's control thread drains and frees. ADR 0003 has the details, including the memory ordering the seqlock needs.

## Reliability rules

- The output safety stage (NaN/Inf to silence, limiter, denormal flushing, gain ramps) is always the last stage before the device. Never bypass it.
- The engine never reads files during playback; tracks are fully decoded into memory first.
- Never modify users' music files unless they have opted in.
- Every failure path gets an automated test: chaos tests for crashes and device loss, fuzzing for anything that parses outside input.

## Working conventions

- The engine library must not depend on Qt and must be able to render offline, without an audio device, so it can be tested headless.
- Every engine change comes with an offline-render test.
- Engine output must not depend on how frames are split into blocks: smoothing, gain ramps, and the limiter work per sample and carry their state across blocks. Golden files are compared with a tolerance; block-size tests are bit-exact (ADR 0003).
- Add dependencies only through `vcpkg.json` (Qt excepted), only when the current phase needs them, and record them in the ADRs.
- Keep diffs small and reviewable: a human reviews every change.
- Stage files by name, never with `git add -A` or `git add .`. In a build loop, the sandbox leaves empty, read-only placeholder files, such as `.bashrc`, `.gitconfig`, and `.mcp.json`, at the top of the worktree.
