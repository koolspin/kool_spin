# Roadmap

Build a small, solid core first, and add features only on top of something already tested and measured. Each phase ends with exit criteria that are checked, not judged by feel.

- Stack and license: [ADR 0001](adr/0001-tech-stack.md).
- Reliability and process model: [ADR 0002](adr/0002-reliability-and-process-model.md). The music keeps playing through any failure short of a kernel panic or power loss.
- Engine threading, IPC, and memory: [ADR 0003](adr/0003-engine-threading-ipc-and-memory.md).
- Library and analysis: [ADR 0004](adr/0004-library-and-analysis.md).
- Desktop UI, and audio on Linux: [ADR 0005](adr/0005-desktop-ui.md).
- Development workflow: `docs/process.md` (written in Phase 0). Each feature goes through spec, acceptance tests, plan, build loop, pull request, and review. Risky core code is built interactively; well-specified breadth work is built by Ralph loops.

Exit criteria are tagged `[auto]` (CI or a loop can verify it) or `[manual]` (needs the maintainer and real hardware). A build loop is done when all of its `[auto]` criteria pass.

## Test hardware

- Linux laptop (Ubuntu 24.04, PipeWire, x86_64) and a Mac.
- The hardware tier's reference machines (`docs/process.md`, "Timing: CI and the hardware tier"): a Linux desktop (Ubuntu 24.04, AMD Ryzen 7 7840HS), the MacBook, and the Linux laptop with the Inpulse 500 where the audio path matters.
- Hercules DJControl Inpulse 500: MIDI controller with a built-in audio interface (24-bit, 44.1 kHz; master on outputs 1–2, headphones on outputs 3–4). Mixxx ships a mapping for it (added in Mixxx 2.5.1).

## Phase 0: Foundations

Goal: a repo where AI-written code is checked automatically before a human reads it, and where build loops can run safely.

**Status:** complete on 2026-11-09. Its last manual check, listening to `ks-tone` through JACK, passed on 2026-11-14.

**How it's built:** interactively. It creates the guardrails the loops depend on.

Build and checks:

- CMake presets: `debug`, `release`, `asan` (ASan + UBSan), `tsan`, `rtsan`, `fuzz` (libFuzzer).
- vcpkg manifest with a pinned baseline; Catch2 v3.
- `.clang-format` and `.clang-tidy`; warnings are errors in CI.
- `KS_NONBLOCKING` macro: `[[clang::nonblocking]]` where `__has_cpp_attribute` reports support, empty otherwise.
- GitHub Actions: Ubuntu 24.04 with Clang ≥ 20 (all presets); macOS arm64 with AppleClang (`debug`, `release`).
- Build and test commands recorded in `CLAUDE.md`.
- `LICENSE` file with the GPL-3.0 text.
- `ks-tone`: plays a sine wave through miniaudio.

Agent workflow:

- `docs/process.md`: the per-feature workflow, and which work is interactive versus looped.
- Templates in `specs/`: a feature spec (requirements, acceptance criteria tagged `[auto]`/`[manual]`, out of scope) and a plan.
- Loop runner: a bash script that starts a fresh `claude -p` process for each pass, so all state lives in files and git. Prompts are versioned in the repo as `PROMPT_plan.md` and `PROMPT_build.md`.
- Stop conditions: a maximum number of passes; all `[auto]` criteria passing; or the same failure three passes in a row, in which case the loop writes `BLOCKED.md` and exits.
- Protected paths (acceptance tests, golden files, sanitizer presets, ADRs): a Claude Code `PreToolUse` hook blocks loop edits to them, and a CI check fails any branch that changes them without the maintainer's approval.
- Loops run in a git worktree on a feature branch, never on `main`, with a narrow permission allowlist and the sandbox. The maintainer pushes and merges.

Exit criteria:

- [x] `[auto]` CI is green on Linux and macOS. *Every pull request since #3.*
- [x] `[auto]` A test that allocates inside a `KS_NONBLOCKING` function fails under the `rtsan` preset. This proves the guardrail fires; the test then becomes an expected failure. *`tests/guardrails/rtsan_canary.cpp` also covers locking a mutex.*
- [x] `[auto]` A loop's attempt to edit a protected file is blocked by the hook, and a branch that changes a protected file fails CI. *`tests/guardrails/protected_paths_test.sh`, a real `claude -p` run, and pull requests #4 and #5.*
- [x] `[manual]` `ks-tone` plays on Linux (PipeWire through the JACK API, and ALSA) and on macOS. *Confirmed by the maintainer on 2026-11-09 on Linux with the PulseAudio and ALSA backends, including the Inpulse 500 via `--device`; on 2026-11-10 on macOS; and on 2026-11-14 through JACK via PipeWire (`pw-jack`, from `pipewire-jack`).*
- [x] `[manual]` A trial loop on a small feature (such as `ks-tone` command-line options) runs end to end: it plans, builds, stops when its criteria pass, and writes a pull request description. A deliberately impossible task ends in `BLOCKED.md`. *`ks-tone` options: 1 plan pass and 8 build passes, $6.76, pull request #5. A spec requiring a new library ended in `BLOCKED.md` after one planning pass.*

## Phase 1: Headless engine and process model

Goal: glitch-free playback of real tracks, controlled from a CLI, that survives crashes of every other process and recovers from crashes of its own.

[ADR 0003](adr/0003-engine-threading-ipc-and-memory.md) decides the engine's threads, the shared-memory and socket protocols, and how tracks are held in memory. It also splits this phase in two:

- **Phase 1a** builds the engine as a library, in one process.
- **Phase 1b** separates the processes and adds crash recovery.

The shared-memory primitives have their final layouts from 1a on, so 1b changes what backs them, not the engine.

### Phase 1a: Engine library

**Status:** complete on 2026-11-14.

**How it's built:** interactively for the shared-memory primitives, the render core and its drivers, the deck's interpolator, and the output safety stage. Loops for the mixer, the development harness, and the fuzz tests.

- Shared-memory primitives: the SPSC command ring, the seqlock state block, and the region they live in, backed by anonymous memory until 1b. The command decoder.
- `AudioBackend` interface, with a miniaudio implementation and an offline implementation for tests. The offline backend runs either as fast as possible (golden tests) or paced in real time while recording its output (chaos and soak tests). It can simulate device loss.
- Render core: one render function, called by one driver at a time. Device loss: a freewheel driver keeps the engine clock running on a timer, and the engine reattaches when the device returns.
- Deck: load (from a track already in memory), play/pause, seek, cue point, and variable rate including reverse, using an interpolating resampler. Track-to-device sample-rate conversion is folded into the same rate, so there is one interpolation stage.
- Mixer: N decks, channel gain, crossfader, a main bus and a headphone-cue bus, and mapping of buses to the channels of one device.
- Output safety stage: NaN/Inf to silence, limiter, denormal flushing, gain ramps.
- State out, including a visual play position (frame, host time, output latency) for the future waveform view. The resume state, and its validation.
- Development harness: drives the engine in one process from a script, playing synthetic signals or WAV files (through miniaudio's built-in decoder), either through a device or rendered to a file. It's for listening and soak tests, and isn't shipped.

Exit criteria:

- [x] `[auto]` Offline-render golden tests for the deck and mixer: seek, rate change, reverse, crossfade. Golden files are compared with a tolerance. Property tests show the output doesn't depend on block size, bit for bit. *The deck's golden file covers seeks, rate changes, and reverse; the mixer's covers a crossfade. The deck, mixer, and resume tests check that block size doesn't change the output.*
- [x] `[auto]` Engine tests are clean under the `rtsan`, `tsan`, and `asan` presets. The command decoder and the resume-state validator are fuzzed under `fuzz`. *In CI on every pull request. Fuzz targets: the command decoder, the resume state, and the harness's script parser.*
- [x] `[auto]` Lock-free primitives pass stress tests on macOS arm64, whose weaker memory ordering exposes bugs that x86 hides. *The ring and seqlock thread tests run in CI on macOS arm64; the shm-primitives spec's mutation check showed they catch real ordering bugs.*
- [x] `[auto]` Simulated device loss keeps the clock running, and the engine resumes at the right position when the device returns. *The device-loss tests, such as "Output: a silent device loss keeps the clock running": the clock and every block's position stay within tolerance through the loss and the return.*
- [x] `[auto]` A corrupted resume state is rejected: the engine starts clean with decks paused, and never crashes. *"Resume state: every corruption is rejected", "Resume: a corrupted resume state starts clean", and the resume-state fuzz target.*
- [x] `[manual]` Pulling and reconnecting the Inpulse 500's USB cable mid-playback behaves like the simulated device loss. *Confirmed by the maintainer on 2026-11-14 with `src/apps/harness/scripts/cable-pull.harness` and the hidden cable test: on a Linux laptop through PipeWire's PulseAudio backend, and on a Mac through CoreAudio.*
- [x] `[manual]` One-hour soak test through the harness on the Inpulse 500's audio interface: 4 decks, 128-frame buffer at 44.1 kHz (2.9 ms), scripted loads, seeks, and rate changes, with no buffer underruns caused by the engine. *Confirmed by the maintainer on 2026-11-14 with `src/apps/harness/scripts/soak.harness` on a Linux laptop, through JACK via PipeWire with the graph forced to 44.1 kHz and 128 frames: no late blocks. It also ran clean on a Mac through CoreAudio at 128 frames.*

### Phase 1b: Processes and crash recovery

**Status:** complete on 2026-12-05.

**How it's built:** interactively for the shared-memory segments, the sockets, and the supervisor's restart logic. Loops for the decode worker, `ks-play`, and the fuzz tests.

- Supervisor, engine, and decode-worker processes, plus `ks-play`, a CLI client for manual testing. The supervisor is the hub: it creates every shared-memory segment and passes it on.
- Shared-memory segments (memfd on Linux, unlinked POSIX shared memory on macOS) and the Unix-socket control channel.
- Track loading: a worker decodes with FFmpeg into shared memory, which the engine maps read-only. Playback can start before decoding finishes. Track memory is locked when the OS permits. Tracks are capped at 2 GiB each, within a total memory budget.
- Engine restart: the engine publishes its state to shared memory. After a crash or a hang, the supervisor restarts it. It resumes with a fade-in, at the position the decks would have reached if they had kept playing. Crash-loop guard.
  - **Step 7a, engine restart after an exit: done** (pull request #43; `specs/engine-restart/spec.md`).
  - **Step 7b, hang detection: done** (`specs/hang-detection/spec.md`). The supervisor kills an engine whose heartbeat stands still for 500 ms, through 7a's restart path, and reports one whose control thread stops answering pings, killing it only once no deck is playing (ADR 0003 §11, "Hangs").
  - Not 7b: supervisor crash, the session journal, and the health checks, which are the bullets below.
- Supervisor crash: the other processes keep running, and relaunching offers to stop the orphaned engine.
  - **Step 8: done** (`specs/supervisor-crash/spec.md`). A relaunch can't find an orphan in another runtime directory, or in one that has been removed. Step 9a fixes that.
- Session journal, written by the supervisor. The previous session is restored, paused, at launch.
  - **Step 9a, the state folder and its locks: done** (`specs/state-folder/spec.md`). The supervisor and the engine also hold a lock in the journal's folder, best effort, so a relaunch finds an orphan in another runtime directory, or in one that has been removed.
  - **Step 9b, writing the journal: done** (`specs/session-journal/spec.md`). The supervisor records the decks and the mixer in `session.journal`, written atomically by its own thread whenever something changed, and the parser is fuzzed.
  - **Step 9c, restoring the session: done** (`specs/session-journal/spec.md`). At launch, before the engine starts, the supervisor restores the decks and the mixer from the journal, paused, through a resume slot and `--track`. Entries it can't restore are kept in the journal for the next launch; a changed file starts at 0; after an orphan, playing decks move on by the time it played on.
- Per-process logs through shared memory, with shared timestamps.
- Health checks reported by `ks-play`: real-time priority, memory locking, CPU power profile, battery. System sleep is blocked while decks are loaded.
  - **Step 10a, the health checks and memory locking: done** (`specs/health-checks/spec.md`). The engine raises its device thread to real-time priority if it can, locks its memory with `mlockall(MCL_CURRENT | MCL_ONFAULT)` on Linux and each track as it decodes, and once a second checks priority, memory locking, the power profile and source, and render load. It logs what starts failing, and `ks-play health` prints the health block.
  - **Step 10b, keeping the machine awake: done** (`specs/health-checks/spec.md`). While a deck is loaded, and for 5 s after, the supervisor runs `systemd-inhibit` (Linux) or `caffeinate` (macOS) around a `cat` on a pipe the engine also holds, so sleep stays blocked while the engine plays, even after a supervisor crash. A tool that fails is reported once and tried again every 30 s, and `ks-play health` shows whether sleep is blocked.

Exit criteria:

- [x] `[auto]` Tests are clean under the `rtsan`, `tsan`, and `asan` presets. Socket message parsing, the track segment header, and the session journal are fuzzed under `fuzz`. *In CI on every pull request, and in the nightly stress jobs (every test ten times on Linux `tsan` and macOS `release`), which first passed on 2026-12-04. Fuzz targets: the socket protocol, the track segment, and the session journal, besides the command decoder, the resume state, the harness's script parser, log records, and `ks-play`'s arguments.*
- [x] `[auto]` Killing `ks-play` or a decode worker with `kill -9` during playback leaves no gap in the recorded output. *"Chaos: killing a client, a worker, or a file leaves no gap" (step 7a): a 440 Hz sine's zero crossings stay within one frame of their spacing across each kill.*
- [x] `[auto]` Killing the engine with `kill -9` resumes playback at the right position with a fade-in. Restart time is measured; target under 1 second. *"Restart: kill -9 resumes at the right position" (step 7a): the position is within 10 ms and the restart time is printed.*
- [x] `[auto]` An engine whose audio thread stops making progress is killed and restarted, and resumes the same way as after a crash. *"Hang: a stalled heartbeat is killed and the deck resumes" (step 7b): `SIGSTOP` freezes the engine, the supervisor kills it within 1.5 s, and the deck resumes at the right position with a fade-in. On the Inpulse 500, confirmed by the maintainer on 2026-12-05 on Linux and macOS: `kill -STOP` on `ks-engine` is killed and restarted, and the deck fades back in where it would have been.*
- [x] `[auto]` Killing the supervisor with `kill -9` leaves playback running. Relaunching reports the running engine and can stop it. *"Supervisor crash: playback has no gap", "Relaunch: without a terminal, the engine is left running", and "Relaunch: --stop-previous stops it and starts a session" (step 8). On the Inpulse 500, confirmed by the maintainer on 2026-12-05 on Linux and macOS: playback goes on after `kill -9` with sleep still blocked, and a relaunch reports the engine and stops it.*
- [x] `[auto]` Corrupted shared state makes the engine start clean with decks paused; it never crashes. *"Engine process: corrupted state starts clean" (step 7a), and the crash-loop guard's clean restart.*
- [x] `[auto]` Deleting a playing track's file doesn't interrupt playback. *"Supervisor tracks: deleting the file while it plays" (pull request #39): a 10-minute WAV is deleted as soon as it loads, and it still decodes in full while the deck plays on, on Linux and macOS. The recorded output has no gap: "Chaos: killing a client, a worker, or a file leaves no gap" (step 7a).*
- [x] `[auto]` After all processes are killed, relaunching restores the previous session with decks paused. *"Journal restore: after everything is killed" (step 9c): two decks, their rates, cue points, and the mixer come back, each deck within a block of the journal's position.*
- [x] `[manual]` Removing the USB drive that holds a playing track doesn't interrupt it. *Confirmed by the maintainer on 2026-12-05 on Linux and macOS: the track, loaded through `ks-play`, played on with no gap.*
- [x] `[manual]` The one-hour soak test passes again with all processes running, driven through `ks-play`. *Confirmed by the maintainer on 2026-12-05 on Linux and macOS, on the Inpulse 500 at 128 frames and 44.1 kHz: a script drove `ks-play` as `soak.harness` drives the harness (4 decks; every minute a reload, seeks, and rate changes, reverse included; the crossfader every 5 s), with no late blocks and no failed commands.*
- [x] `[manual]` After a reboot, launching restores the previous session with decks paused. *Confirmed by the maintainer on 2026-12-05 on Linux and macOS: two decks came back paused near their positions, with their rate, cue point, crossfader, and fader.*

## Phase 2: Library and analysis

**Status:** complete on 2026-12-22.

Goal: find any track instantly, and give every track a trustworthy beat grid.

**How it's built:** interactively for specs and acceptance tests, the supervisor's library jobs, and the BPM evaluation. Loops for the schema and migrations, search, scanner, analysis workers, and BPM tuning against the protected evaluation set. [ADR 0004](adr/0004-library-and-analysis.md) decides the design, and §11 lists the steps.

- Library component (Qt-free): SQLite schema with versioned migrations, in WAL mode with `synchronous=FULL`. Tables for tracks, analysis results, cue points, crates and playlists. One process owns the database: `ks-library`, a CLI client of the supervisor, in this phase, and the UI process from Phase 3.
- Rotating database backups at startup. Waveform summaries in a cache folder. Music files are never modified.
- Scanner: library folders rescanned on request, a content hash of the audio so moved, renamed, or retagged files keep their analysis, and incremental rescans that skip unchanged files. TagLib metadata reading runs in worker processes, which the supervisor starts at low priority.
- Full-text search with FTS5.
- Analysis in worker processes: beat grid and BPM (qm-dsp), 3-band waveform summaries, loudness (EBU R128). Results are stored with the analyzer version, so analyzer improvements trigger re-analysis.
- BPM evaluation harness on a labeled dataset, reporting the standard Accuracy1 (within 4% of the true tempo) and Accuracy2 (Accuracy1, but also accepting ×2, ×3, ½ and ⅓ octave errors). The dataset and scoring code are protected paths.

Exit criteria:

- [x] `[auto]` Search over a synthetic 100k-track library returns in under 20 ms at p95. *"Search: timing 100000 files" (step 5, pull request #84), in the hardware tier, over a deterministic generated library (`tests/acceptance/search/generator.h`): 8.9 ms at p95 on the Linux desktop and 5.5 ms on the MacBook, on 2026-12-21. In CI, `SearchResults::steps` checks that every search uses its index.*
- [x] `[auto]` Rescanning an unchanged 10k-track library takes seconds, not minutes. *"Scanner: timing a rescan of 10,000 unchanged files" (step 4, pull request #83), in the hardware tier: 0.030 s on the Linux desktop and 0.023 s on the MacBook, against a limit of 2 s, on 2026-12-21. In CI, "Scanner: a rescan of 10,000 unchanged files" checks that the rescan opens none of them.*
- [x] `[auto]` A BPM accuracy baseline is recorded, and CI fails on regressions. *"BPM: the synthetic set" on every pull request, and the nightly job "BPM / GiantSteps" (step 7a; `specs/bpm-evaluation/spec.md`): `ks_bpm_eval` fails if a score drops more than one point below its committed baseline. Recorded on 2026-12-18: Accuracy1 64.58%, Accuracy2 100%, and grid 41.67% on the synthetic set; Accuracy1 36.76% and Accuracy2 54.01% on GiantSteps. Recorded again on 2026-12-21, after the analyzer was tuned (step 7b; `specs/bpm-tuning/spec.md`): Accuracy1 85.42%, Accuracy2 100%, and grid 85.42% on the synthetic set; Accuracy1 85.63% and Accuracy2 97.13% on GiantSteps.*
- [x] `[auto]` A worker crashing on a malformed file flags that file, and the scan continues. Tag parsing is fuzzed. *"ks-library scan: a worker crash flags its file" and "Scanner: refused files are flagged" (step 4): the other files are stored, the crashed one is flagged and not asked for again until it changes, and the scan exits 0. "ks-library analyze: a worker crash flags its track" (step 6b) does the same for analysis. Tag parsing is fuzzed by `ks_tag_reader_fuzz` (step 3a) and `ks_end_tags_fuzz` (step 3b), and the library's messages, analysis segment, and cache files by `ks_socket_protocol_fuzz`, `ks_analysis_segment_fuzz`, and `ks_analysis_cache_fuzz`.*
- [x] `[auto]` Killing the database-owning process mid-write leaves the database consistent. *"Library: killed mid-write", "Library: killed mid-migration", and "Library: killed mid-backup" (step 2, pull request #77): a writer killed with `SIGKILL` at random moments leaves a database that passes `PRAGMA integrity_check`, with every transaction all there or not at all, and no damaged backup, on Linux and macOS.*
- [x] `[manual]` Scanning and analysis at full load cause no audio underruns during playback. *Confirmed by the maintainer on 2026-12-22 on Linux and macOS, on the Inpulse 500 at 128 frames and 44.1 kHz, with real libraries. A script drove `ks-play` as in Phase 1b's soak (4 decks, a reload every 2 minutes, the crossfader every 5 s) through five phases: 2 minutes of the decks alone; `ks-library scan --full`; `ks-library analyze --all` for up to an hour; a minute with the decks paused, when the pool grew to 4 workers; and 3 minutes with the decks playing again while analysis ran, when it fell back to 1 as the running jobs finished (ADR 0004 §3). No phase had a late block, and no `ks-play` command failed. On a Linux laptop, through JACK via PipeWire: the scan read 485 files in 5 s, and analysis finished all 485 tracks in 13 minutes with 1 worker; the engine's peak render load was 0.495 of a period, and its log had no late block. On a MacBook, through CoreAudio: the scan read 3,077 files in 35 s, and analysis did 2,948 of 3,076 tracks in the hour with 1 worker; the peak render load was 0.034. The Linux run needed setup by hand, listed under Phase 3.*

## Phase 3: Desktop UI

Goal: see the decks.

**How it's built:** interactively for the PipeWire backend, the UI process, the waveform renderer and its sync to the visual play position, and anything specific to macOS. Loops for the deck views, the library browser, and settings and corrections. [ADR 0005](adr/0005-desktop-ui.md) decides the design, and §11 lists the steps.

- `ks-ui`: a Qt 6.12 Qt Quick process that hosts the library component. **The process and a plain window: built in step 3** (`specs/ui-process/spec.md`); the library comes in step 6.
- Deck views: scrolling 3-band waveform rendered on the GPU (`QQuickRhiItem`), track overview, beat-grid overlay, transport controls. **The scrolling waveforms and their grid lines: built in step 4** (`specs/waveforms/spec.md`). **The rest, with the mixer's controls and the keyboard: built in step 5** (`specs/deck-views/spec.md`). **The main level meter: built after it, in a step of its own** (`specs/level-meter/spec.md`), since the engine has to measure and publish the levels.
- Library browser backed by the database.
- Watching library folders as they change (inotify on Linux, FSEvents on macOS), moved here from Phase 2 (ADR 0004 §5).
- Health check shown before playing.
- A settings page, with the BPM range that tempos are shown in: at least an octave wide, 65 to 140 by default (ADR 0004 §8). Changing it takes effect at once, without analyzing again.
- Correct a track's tempo: halve, double, or enter it. The correction is the track's own, and stands whatever the range: one range can't suit every track, and some tempos are found wrong in ways that halving and doubling don't fix.
- Moving a track's grid by half a beat, as shown: a tempo halved to fit the range can leave the grid's lines on the off-beats, and the analyzer can't tell (`specs/bpm-tuning/spec.md`, "Out of scope").
- Linux audio setup, found in Phase 2's full-load check, where it had to be done by hand on the Linux laptop. It comes before anything else in this phase ships. ADR 0005 §1 and §2 decide it: our own PipeWire backend, by default. **Built in step 1** (`specs/pipewire-backend/spec.md`, `specs/pipewire-default/spec.md`).
  - It plays through the chosen device only. miniaudio's JACK backend connects every playback port in the graph, so main and cue would also play through a laptop's own speakers.
  - It asks for its own period and rate, without `pw-jack`, `pw-metadata`, or a change to PipeWire's settings.
  - It gets real-time priority on a stock Ubuntu, through PipeWire's own real-time module. If it can't, the health check gives the user the exact fix.

Exit criteria:

- [x] `[auto]` Killing the UI with `kill -9` during playback causes no audio interruption. The UI restarts and shows the correct state. *"Chaos: killing the UI leaves no gap" (step 3; `specs/ui-process/spec.md`): the real `ks-ui`, under `kool_spin --ui`, is killed while a deck plays. The recording has no gap, and the new window's log gives both decks' files, playing and paused, at the engine's positions.*
- [x] `[manual]` Waveforms render at the display refresh rate with 4 decks on a target laptop.
- [x] `[manual]` The waveform playhead is latency-compensated: it shows what is audible, not what was just rendered.

## Phase 4: Controllers

Goal: play with real hardware, even without a screen.

**How it's built:** interactively for embedding QuickJS-ng (interrupt handling, error containment). Loops for the Mixxx control-name compatibility layer and the mapping loader.

- libremidi with hot-plug, in the engine process.
- Control bus using Mixxx's control names (`[Channel1]`, `play`, and so on).
- Mapping runtime on QuickJS-ng in the engine process, loading Mixxx XML and JS mappings unchanged; MIDI learn.
- Recorded Inpulse 500 MIDI sessions, replayed through a virtual MIDI port in tests.

Exit criteria:

- [ ] `[auto]` With the UI killed, recorded Inpulse 500 MIDI replayed through a virtual port still controls playback: play, cue, EQ, crossfader.
- [ ] `[auto]` A mapping script that throws or loops forever is stopped and logged; audio is unaffected.
- [ ] `[manual]` The Hercules DJControl Inpulse 500 works with Mixxx's stock mapping, unchanged.
- [ ] `[manual]` Unplugging and replugging the controller mid-set doesn't interrupt audio, and the mapping rebinds.

## Later (unordered)

Key lock (Rubber Band v3), sync and quantize, hot cues, loops, beat jump, effects, HID controllers, a keyboard mapping that users can customize (with a larger nudge, such as ±8%, for a track that's far behind), key detection, Ableton Link, rekordbox/Serato/Traktor library import, recording, stem separation, Windows (with ASIO and its own IPC layer), OS-level sandboxing of worker processes (seccomp or Landlock on Linux, sandbox profiles on macOS), and a dedicated library-database process if UI restarts prove disruptive.

Deferred by ADR 0003:

- headphone cue on a second audio device, with clock-drift compensation;
- a fallback audio device during device loss;
- a new supervisor adopting a running engine after a supervisor crash;
- tracks longer than the 2 GiB cap, held compressed in memory;
- a native CoreAudio backend, if Phase 3 finds miniaudio's timing too coarse for the waveform playhead.

## Open design questions

None at the moment. The questions raised before Phase 1 (headphone cue on a second device, the shared-memory lifecycle, and the track memory cap) are settled in [ADR 0003](adr/0003-engine-threading-ipc-and-memory.md).
