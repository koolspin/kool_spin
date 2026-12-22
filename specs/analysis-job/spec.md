# Feature: The analysis job (step 6a)

- **Status:** Approved by the maintainer on 2026-12-14. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 6a (ADR 0004 §11, step 6)
- **Built by:** interactive

## Goal

Teach `ks-worker` its second library job: decode a file once, and from that one pass find its beats and a constant beat grid (qm-dsp), measure its loudness (libebur128), and make a 3-band waveform summary. The small results come back in a message; the beats and the waveform, which can be larger than a message, come back in a shared-memory segment that the supervisor creates. `ks-library analyze-file <file>...` prints what a worker finds, without touching the database. Step 6b stores the results, and adds `ks-library analyze`.

## Context

- **ADRs that apply:**
  - **ADR 0004 §2:** analyzing a file decodes it and produces its beat grid, loudness, and waveform summary, in `ks-worker`, one job per process. Bulk results go through a shared-memory segment that the supervisor creates and passes to the worker and to `ks-library`; small ones travel in messages. Results are untrusted: `ks-library` validates everything a worker sends, and the result parsers are fuzzed. A worker that crashes, hangs, or refuses a file ends that job only.
  - **ADR 0004 §3:** library jobs share one queue and one pool, behind deck loads, at nice 10.
  - **ADR 0004 §8:** one job decodes a file once and runs everything on the result. A constant beat grid is a BPM and the position of the first beat, fitted to the detected beats; the beats are kept too. The BPM is folded into a range, which is a setting chosen by the evaluation (step 7). Each analyzer has a version, stored with its result. Positions are in frames of the file's audio, at its rate.
  - **ADR 0003 §7:** segments have no names, travel as descriptors, and start with a header (magic, version, kind); a process takes a segment's size from its own mapping, never from a header.
  - **ADR 0002:** workers are disposable, and are allowed FFmpeg, qm-dsp, and libebur128.
- **What exists:**
  - **`ks::decode`** (`specs/decode-worker/spec.md`): `Decoder` gives a file's best audio stream as interleaved stereo 32-bit float at the stream's own rate, and refuses what it can't use, including a file longer than a track can be (`TooLong`, over `kMaxTrackFrames`, 2²⁸ frames).
  - **The read job** (`specs/read-job/spec.md`) and **library jobs** (`specs/library-jobs/spec.md`): `ks-worker --library`, the supervisor's queue, pool, caps, timeout, and logs, `ks::client::Session::start_read()`, and `ks-library read`. `read_identity()` hashes a file's compressed packets, leaving out ID3v1 and APEv2 tags at its end (`kAudioHashVersion` 2).
  - **The dependencies** (step 1): qm-dsp's onset detection and `TempoTrackV2`, vendored as `ks::qm_dsp`, and libebur128, with smoke tests in `tests/deps/`.
  - **Segments** (`specs/segments/spec.md`): `SegmentFactory::create()` and `Region::map()`. A track segment is 2 GiB of address space, which costs nothing until it's written.
  - **The socket protocol:** types 1 to 31 are taken. A frame carries up to 8 descriptors, and a body up to 64 KiB.
- **The maintainer's design choices** (2026-12-14):
  - step 6 is split in two, as step 3 was: this step, the job from the worker to `ks-library analyze-file`; and step 6b, schema version 4, the waveform cache, analyzer versions and flags in the database, and `ks-library analyze`;
  - tracks are analyzed only by `ks-library analyze` (step 6b), never by a scan.
- **The API exists before the code:** as in the earlier steps, the acceptance tests compile against headers whose bodies are stubs until this spec and the tests are approved.

## Requirements

### The analyzers

1. **`ks::analysis`,** a static library in `src/analysis/`, with public headers in `<ks/analysis/...>`. It links qm-dsp and libebur128 privately, and none of its headers includes them. Only workers link it (ADR 0002). It does no I/O: it takes samples, so tests feed it signals they make. What an analysis finds (`<ks/analysis/results.h>`), grids and folding (`<ks/analysis/grid.h>`), and the versions (`<ks/analysis/versions.h>`) are in a second library beside it, `ks::analysis_results`, which has no dependencies of its own, so that `ks::client` and `ks-library` can use them without linking the analyzers.
2. **`Analyzer`** (`<ks/analysis/analyzer.h>`) is made with a sample rate, from `kMinTrackRate` to `kMaxTrackRate`. `add(std::span<const float>)` takes interleaved stereo frames, as `Decoder::read()` gives them, any number at a time; `finish()` returns an `Analysis` (requirement 8), once. It streams: it keeps no more of the audio than one analysis window, and what it keeps grows only with the track's beats, detection function, and waveform.
3. **Blocks don't matter:** `finish()` returns exactly the same `Analysis`, bit for bit, however the same frames were split into calls to `add()`.
4. **Bad samples:** a sample that is NaN or infinite counts as 0 everywhere. A finite sample outside −1 to 1 is used as it is.
5. **The beats,** from qm-dsp:
   - the input is the mono mix, `(left + right) / 2`, in `double`;
   - the step is `round(rate × 0.01161)` frames (512 at 44.1 kHz), and the window the smallest power of two that is at least `rate / 50` frames (1,024 at 44.1 kHz), as Mixxx's analyzer uses qm-dsp;
   - `DetectionFunction` with `DF_COMPLEXSD`, `dbRise` 3, and no adaptive whitening, on windows that start at frames 0, step, 2 × step, and so on; the last windows, which run past the end, are filled with zeros, so that every frame is in at least one window;
   - `TempoTrackV2::calculateBeats()` on the whole detection function, in `finish()`, given the grid's period (requirement 6) throughout, so that the beats follow its tempo. (Amended in step 7b: `calculateBeatPeriod()` chose the periods, from windows of about 6 s, and often found two thirds of the tempo. `specs/bpm-tuning/spec.md`, requirements 1 to 4, has the method.);
   - a beat at detection-function index `i` is at frame `i × step`, with no offset (open question 5). Beats are whole frames, in increasing order, each below the track's length;
   - only the beats where there is music are kept: those from 4 steps before the first index whose detection-function value is at least 1% of the largest, to 4 steps after the last. `TempoTrackV2` carries its beats on through silence: it finds 10 beats in 10 s of digital silence, and 20 in 10 s that hold only 3 clicks. Where the detection function is 0 throughout, there are no beats. (Added while building: a track with fewer than 641 detection-function values, about 7.4 s, has no beats either. The tracker estimates the tempo over frames of 512 values, 128 apart, needs two of them, and leaves its periods unset with fewer.)
6. **The grid** is fitted in `finish()`. (Amended in step 7b, at `kBeatsVersion` 2: one tempo is chosen from the onsets of the whole track, and the grid is fitted to those onsets, not to the beats, as `specs/bpm-tuning/spec.md`, requirements 1 to 3, says. No grid with fewer than 4 beats, the bounds in the third point, and the fourth still hold. Version 1 fitted it to the beats, as the second point says.)
   - with fewer than 4 beats, there is no grid;
   - otherwise, the period is first estimated as the median of the intervals between beats. Each beat is numbered by how many estimated periods, rounded, it lies after the one before it, so that the estimate's error doesn't add up along the track. An interval that isn't within a quarter of a period of a whole number of periods, at least one, breaks the beats into runs, and the grid is fitted to the longest run, with at least 4 beats: the tracker sometimes moves from the beat to the off-beat, as it did once in the 174 BPM click tracks. A least-squares line through (number, frame) gives the period and the first beat's position. (Amended while building: beats were numbered from the first, which put the 90 BPM clicks at 91.15, since beats on 512-frame steps make the median off by up to half a step, and the error added up over 90 beats.);
   - the grid's BPM is `60 × rate / period`, and its first beat is the fitted position moved by whole periods to the earliest one at or after frame 0, in frames, as a `double`. A BPM outside 10 to 1,000, or a first beat after the end, is no grid;
   - the BPM is as found, not folded (requirement 7).
7. **Folding** is a pure function, `fold(Grid, BpmRange) → Grid` (`<ks/analysis/grid.h>`). A `BpmRange` is `low` to `high`, both inclusive, with `low` above 0 and `high` at least `2 × low`, so that every tempo has a fold inside it; `valid()` says whether a range is. `fold()` doubles the BPM while it's below `low`, and halves it while it's above `high`, and keeps the first beat. A BPM already in the range isn't changed: the range is wider than an octave, so both 70 and 140 are in it, and which of them a track gets is the beat tracker's choice. `kDefaultBpmRange` is 65 to 140, the maintainer's choice in step 7b, until the user sets their own. (Amended: it was 60 to 175, provisionally.) The worker doesn't fold; whoever shows or stores a grid does, with the user's range, so that changing the range doesn't mean analyzing again.
8. **`Analysis`** holds:
   - `grid`: an optional `Grid`, `{bpm, first_beat}`;
   - `beats`: the beats, in frames;
   - `loudness`: `integrated` (LUFS), optional; `range` (LU); `true_peak` (dBTP, the highest of the two channels), optional;
   - `waveform`: `frames_per_point`, and three bytes for each point (requirement 10);
   - `frames`: how many frames it was given.
9. **Loudness,** from libebur128, with `EBUR128_MODE_I`, `EBUR128_MODE_LRA`, and `EBUR128_MODE_TRUE_PEAK`, on both channels at the track's rate, given 4,096 frames at a time whatever `add()` was given. A track whose integrated loudness libebur128 reports as minus infinity (silence, or shorter than its gate) has none; one whose true peak is 0 has none. The range is 0 when libebur128 can't measure one. Each value is kept within requirement 15's ranges: below the lowest, or not finite, it's none (the range 0); above the highest, the highest. Samples far outside −1 to 1, which requirement 4 allows, can measure louder than any music.
10. **The waveform:**
    - **three bands,** split from the mono mix by fourth-order Linkwitz-Riley crossovers (each two second-order Butterworth sections, in `double`) at 250 Hz and 4 kHz: low, below 250 Hz, holds the kick and the bass; high, above 4 kHz, the hats and cymbals (open question 2). A crossover is at most 0.45 of the rate, since one at Nyquist can't be built: at 8 kHz, the upper one is at 3.6 kHz. The filters' state below 10⁻³⁰ is flushed to 0, so that silence never leaves them working on subnormal numbers;
    - **points:** `frames_per_point` is `rate / 100`, rounded down: 441 at 44.1 kHz, about 100 points a second. The track has `ceil(frames / frames_per_point)` points, the last of them perhaps shorter;
    - **values:** for each point and band, the largest absolute value of the band's signal over the point's frames, times 255, rounded, at most 255. Low, mid, and high, in that order, one byte each.

    At about 100 points a second, a 6-minute track's waveform is 108 KB, as ADR 0004 §6 estimates.
11. **Versions** (`<ks/analysis/versions.h>`): `kBeatsVersion`, `kLoudnessVersion`, and `kWaveformVersion`, each 1. The beats version covers the beats and the grid. Any change to what an analyzer gives for the same samples, including a new qm-dsp or libebur128, must raise its version (criterion "Golden results"). A change of FFmpeg that changes decoded samples changes the hash too, if it changes packets, and otherwise only within decoding's rounding, so it raises nothing.

### The result segment

12. **A new kind,** `SegmentKind::Analysis` (6), with its layout in `<ks/ipc/analysis_segment.h>`:
    - its size is `kAnalysisSegmentSize`, fixed, like a track segment's: enough for any track, and costing nothing where it isn't written;
    - the beats start at `kSegmentHeaderSize`: `kMaxAnalysisBeats` (2²²) 64-bit frame numbers;
    - the waveform follows them: `kMaxWaveformPoints` (2²²) points of 3 bytes.

    A track of `kMaxTrackFrames` at `kMinTrackRate` has at most 2,886,403 detection-function steps and 3,355,444 points, so both fit. How many of each the segment holds is in the message (requirement 15), not in the segment.
13. **The supervisor creates it,** one per analysis job, and passes it to the worker with the job. It passes it on to the client with the answer only once the worker has been reaped, so that no process can still write it while the client reads it; then it closes its own descriptor. It closes it, too, on any other answer.

### Messages

14. **Four new types,** following `specs/socket-protocol/spec.md` requirements 20 and 21:

    | Type | Number | From, to | Body | Descriptors | Request ID |
    |---|---|---|---|---|---|
    | `AnalyzeFile` | 32 | Client to supervisor | Empty | 1: the file, open for reading | Non-zero |
    | `Analyze` | 33 | Supervisor to worker | Empty | 2: the file, then the analysis segment | Non-zero |
    | `Analyzed` | 34 | Worker to supervisor | `msg::Analysis` | 0 | The `Analyze`'s |
    | `FileAnalyzed` | 35 | Supervisor to client | `msg::Analysis` | 1: the analysis segment | The `AnalyzeFile`'s |

    Four types, rather than two, so that each has a fixed number of descriptors.
15. **`msg::Analysis`'s body,** in order:
    - `hash_low`, `hash_high`: u64 each; `hash_version`: u32 (requirement 18);
    - `beats_version`, `loudness_version`, `waveform_version`: u32 each;
    - `sample_rate`: u32; `frames`: u64, the frames decoded;
    - `has_grid`: u8, 0 or 1; `bpm`: f64; `first_beat`: f64;
    - `beats`: u64, how many the segment holds;
    - `has_integrated`: u8; `integrated`: f64; `range`: f64; `has_true_peak`: u8; `true_peak`: f64;
    - `frames_per_point`: u32; `points`: u64.

    An f64 is the IEEE 754 bits of a `double`, as a u64. `decode()` refuses, with `BadField`: any version of 0; a `sample_rate` outside `kMinTrackRate` to `kMaxTrackRate`; `frames` above `kMaxTrackFrames`; a flag other than 0 or 1; any f64 that isn't finite; with a grid, a `bpm` outside 10 to 1,000 or a `first_beat` outside 0 to `frames`; `beats` above `kMaxAnalysisBeats` or above `frames`; with integrated loudness, `integrated` outside −200 to 20; `range` outside 0 to 200; with a true peak, `true_peak` outside −200 to 40; a `frames_per_point` other than `sample_rate / 100`; and `points` other than `ceil(frames / frames_per_point)`. A value that is absent must be 0. Each range is written `x >= lo && x <= hi`, so NaN fails it.
16. **What the client checks in the segment:** `ks::client` reads it through `read_analysis(segment, const msg::Analysis&)` (`<ks/client/analysis.h>`), which maps it read-only, checks its header and that its own mapping is `kAnalysisSegmentSize` or more, copies the beats and the waveform into private memory, and only then checks the copies: the beats increase strictly, and each is below `frames`. It returns the whole `Analysis`, or an error saying what was wrong. Every value is read from the segment once.

### The worker

17. **Which job:** a worker with `--library` takes `ReadFile` or `Analyze`, one job per process, and answers `Probe` and `Decode` with `Error` `NotSupported`, as now; one without it answers `Analyze` with `Error` `NotSupported`. Either way, the job carries on. A second job after the first can't arrive: the worker exits when it has replied.
18. **The analysis job:**
    1. It maps the segment read-write and checks its header, kind, and that its own mapping is big enough. If not, it replies `Error` `Unavailable`: the segment is the supervisor's, not the file's fault.
    2. It opens the file as `Decoder::open()` does, refusing what that refuses, `TooLong` included. It reads the file as `read_identity()` does, as if it ended before its ID3v1 and APEv2 tags, and hashes each packet it decodes as `read_identity()` hashes it, so that the hash it reports is the file's audio hash (open question 1). The decoder's samples don't change. (Built as `Decoder::open_hashing()` and `Decoder::audio_hash()` in `<ks/decode/decoder.h>`, which share `read_identity()`'s view of the file without its tags at the end.) A track that decodes to more than `kMaxTrackFrames`, whatever FFmpeg estimated, is refused.
    3. It decodes the whole stream once, giving every frame to an `Analyzer`, and writes the beats and the waveform into the segment.
    4. It replies `Analyzed`, and exits with status 0.

    A refusal, or decoding that fails partway, is `Error` `Refused`, with its text. Reading the file itself failing is `Error` `Unavailable`, as for a read (`specs/library-jobs/spec.md` requirement 12). The job's work, from its `Source` and segment to its `Analyzed` or `Error`, is a function of its own in `<ks/worker_app/analyze.h>`, so that a test can give it sources that fail.
19. **Memory:** the worker holds at most one `read()`'s worth of decoded audio at a time, besides what `Analyzer` keeps (requirement 2).
20. **Stopping:** as for a read (`specs/read-job/spec.md` requirement 18): a stop signal, or the supervisor's socket closing, ends the job within 100 ms, without replying, with status 0. It checks at least every 10 ms while it decodes.
21. **Its lines,** as for a read: **info:** the result: `analyzed `, the BPM as found to two decimals or `no grid`, the beats, the integrated loudness or `no loudness`, the points, and how long the job took; **warning:** a refusal, with `refused: `; a stop; a job its options don't allow.

### The supervisor

22. **`AnalyzeFile` from a client** is taken, checked, and queued as `ReadFile` is (`specs/library-jobs/spec.md` requirement 1): the same answers while stopping and for a descriptor that isn't read-only, and the same caps, counting both kinds of job together. Both kinds share the one queue, oldest first, and the one pool.
23. **Running it,** as a read is run (requirement 8 there), except that the supervisor first creates the segment, and sends `Analyze` with both descriptors. If the segment can't be created, the answer is `Error` `Unavailable`. How the job ends follows requirement 9 there, with `Analyzed` in place of `FileRead`: a valid `Analyzed` becomes `FileAnalyzed`, with the segment, once the worker has been reaped (requirement 13).
24. **Time:** an analysis job may run for `kAnalysisJobTimeout`, 20 minutes, against a read's 5: it decodes the whole file, at nice 10, perhaps four at once. `--library-job-timeout <ms>` replaces both, for tests.
25. **Logs:** the summary line of `specs/library-jobs/spec.md` requirement 13 counts analyses apart: when any analysis has been answered since the last summary, the line ends `, <a> analyzed`: `library jobs: <r> read, <f> refused, <u> unavailable, <a> analyzed`. Without analyses it is as it was.

### `ks-library analyze-file`

26. **`ks::client::Session`** gets `start_analysis(int file)`, which sends `AnalyzeFile` as `start_read()` sends `ReadFile`, and `next_analysis(timeout)`, which returns the next answer to any `start_analysis()`, as `next_read()` returns reads': the request ID, and the `FileAnalyzed` with its segment, or the `Error`. Each keeps the other's answers that arrive while it waits. `next_read()` doesn't change.
27. **`ks-library [--runtime-dir <dir>] analyze-file [--beats] [--waveform] <file>...`** takes files as `read` does (`specs/library-jobs/spec.md` requirements 17, 18, 20, and 21), and reads each result with `read_analysis()`. An invalid segment is a failure of its file, `ks-library: <path>: invalid analysis: <why>`.
28. **Output,** for each file, in the order given:

    ```
    /music/Artist - Title.flac
      hash: 0f3c9a…
      audio: 44100 Hz, 13230000 frames (5:00.000)
      grid: 124.00 BPM, first beat at frame 1234 (0:00.028); as found 248.00 BPM
      beats: 620
      loudness: -8.4 LUFS, range 5.2 LU, true peak 0.3 dBTP
      waveform: 30000 points of 441 frames
    ```

    - The path is as given, with control characters as `\xNN`, and the hash and the length as `ks-library read` prints them.
    - **grid:** folded into `kDefaultBpmRange`, with its BPM to two decimals; the first beat's frame rounded to the nearest, and its time rounded to the nearest millisecond. `; as found <bpm> BPM` is added only when folding changed the BPM. `grid: none` when there is none.
    - **loudness:** `<integrated> LUFS, range <range> LU` if there is an integrated loudness, and `true peak <peak> dBTP` if there is a true peak, joined with `, ` when there are both, each to one decimal; `none` when there's neither.
    - With `--beats`, a line `  beat <n>: <frame>` follows for each beat, numbered from 1; then, with `--waveform`, a line `  point <n>: <low> <mid> <high>` for each point, numbered from 1.

    `--beats` or `--waveform` twice is a usage error.

### Fuzzing

29. **The messages:** the socket-protocol fuzz target decodes the new types, and checks their round trip.
30. **The segment:** `ks_analysis_segment_fuzz` gives `read_analysis()` a segment whose contents, and a `msg::Analysis` whose counts, come from the input. It must never crash or trip a sanitizer, and what it accepts must satisfy requirement 16.
31. **The analyzer:** `ks_analyzer_fuzz` takes a rate and the samples, as float bits (NaN, infinities, and subnormals included), from its input, and splits them into `add()` calls of sizes from the input. `finish()` must give values that `decode()` would accept, with beats that `read_analysis()` would. The segment's target runs 1,000,000 inputs under the `fuzz` preset, and the analyzer's 50,000: each of its inputs builds an analyzer, and it runs about 220 a second, so a million would take 75 minutes. (Amended while building.)

### The documents

32. **ADR 0004:** §11 splits step 6 into 6a and 6b; §2 says that an analysis job reports the audio hash of what it analyzed; §8 records the waveform's bands and resolution.
33. **`CLAUDE.md`'s status** records step 6a.

## Acceptance criteria

The tests are in `tests/acceptance/analysis-job/`. As `docs/process.md` says ("Timing: CI and the hardware tier"), no test that CI runs checks a speed: a deadline in one only catches a hang, with at least ten times what the work takes on a quiet machine, and fails at once. What is about speed, a stop within 100 ms and how long an analysis takes, is a `[hardware]` test, which skips itself except under `tools/hardware.sh`. Signals are made by the tests (click tracks as in `tests/deps/qm_dsp_test.cpp`, sines, and silence), written as WAV files where a file is needed. `make.sh` there makes the one fixture that needs an encoder: a 30-second FLAC of a drum pattern at 126 BPM, committed.

The analyzers (`analyzer_test.cpp`):

- [ ] `[auto]` **Click tracks:** for 60-second click tracks at 90, 120, 126, 140, and 174 BPM, at 44.1 and 48 kHz, with the first click at 0.25 s, the grid's BPM as found is within 0.05 of the true tempo, or of half or twice it (step 7 scores which), its first beat within 10 ms of a click, and at least 95% of the beats within 20 ms of one. (test: "Analysis: click tracks")
- [ ] `[auto]` **Blocks don't matter:** the same click track and the FLAC fixture's samples, given in one `add()`, in 1-frame, 37-frame, and 4,096-frame calls, and in calls of random sizes, give identical `Analysis` values, bit for bit. (test: "Analysis: the result doesn't depend on block sizes")
- [ ] `[auto]` **Loudness:** EBU Tech 3341's test 1 (a 1 kHz sine at −23 dBFS, 20 s, 48 kHz) measures −23.0 LUFS within 0.1; EBU Tech 3342's test 1 (−20 then −30 LUFS, 20 s each) has a range of 10 LU within 1; a 997 Hz sine at −6 dBFS has a true peak of −6 dBTP within 0.2. 10 s of silence has no integrated loudness and no true peak. (test: "Analysis: loudness")
- [ ] `[auto]` **The waveform:** at 44.1 kHz, a sine at −6 dBFS gives, in every point after the first 0.1 s, 128 within 8 in its own band and at most 16 in the others: 60 Hz in low, 1 kHz in mid, and 10 kHz in high. 10 s has 1,000 points of 441 frames; 10 s at 48 kHz, 1,000 of 480; 10 s and one frame at 44.1 kHz, 1,001. A full-scale 60 Hz square wave, whose low band peaks above full scale, gives 255 in the low band of every point after the first 0.1 s, not a value that wrapped. (test: "Analysis: the waveform")
- [ ] `[auto]` **Little or nothing:** 0 frames, 1 frame, and 10 s of silence give no beats, no grid, no loudness, and the right number of points, all 0, without failing. A click track with 3 clicks, half a second apart, in 10 s, gives at most 3 beats, each within 20 ms of a click, and no grid. A 120 BPM click track with 5 s of silence before its first click and after its last has no beat more than 50 ms before the first click or after the last. (test: "Analysis: silence and short tracks")
- [ ] `[auto]` **Bad samples:** a click track with NaN, infinity, and minus infinity in 1% of its samples gives the same `Analysis` as the same track with zeros there. (test: "Analysis: bad samples count as silence")
- [ ] `[auto]` **Folding:** with the default range, 60 → 60, 70 → 70, 140 → 140, 175 → 175, 59.9 → 119.8, 29 → 116, 20 → 80, 175.1 → 87.55, 400 → 100; the first beat never changes. Ranges with `low` of 0 or below, and with `high` below `2 × low`, aren't `valid()`. (test: "Analysis: folding a grid")
- [ ] `[auto]` **Golden results:** the FLAC fixture's grid, beats, loudness, and waveform match values recorded in the test when the analyzers are built: BPM and first beat within 0.001; the beats' count, first, last, and sum exactly; loudness within 0.01; each band's sum over the waveform within 0.1%, and the points at 1, 10, and 20 s within 1 in each band. A new qm-dsp, libebur128, or FFmpeg that changes them fails this test, and needs a version raised. (test: "Analysis: golden results")

The job (`worker_test.cpp`), with the test as the supervisor:

- [ ] `[auto]` **An analysis:** given a click-track WAV, a worker with `--library` replies `Analyzed` with what `Analyzer` gives in the test's own process, and the hash `read_identity()` gives; the segment holds the same beats and waveform; the worker exits with status 0, and its log has `analyzed `. (test: "Worker: analyzing a file")
- [ ] `[auto]` **The hash matches the read job's:** for every fixture of `tests/acceptance/read-job/data/`, and its copies with ID3v1 and APEv2 tags at the end, the analysis job's hash is `read_identity()`'s. (test: "Worker: an analysis reports the audio hash")
- [ ] `[auto]` **Refusals:** a text file gets `Refused`; a sparse WAV longer than a track can be gets `Refused` with `TooLong`'s text; a source that fails with `EIO` halfway gets `Unavailable`; a segment of the wrong kind, and one too small, get `Unavailable`; an `Analyze` frame with one descriptor gets `BadMessage`. Each worker exits with status 0. (test: "Worker: refusing to analyze a file")
- [ ] `[auto]` **The wrong job:** without `--library`, `Analyze` gets `NotSupported`, and a `Probe` after it is still probed; with it, `Probe` gets `NotSupported`, and an `Analyze` after it is still analyzed. (test: "Worker: analysis only with --library")
- [ ] `[auto]` **Stopping:** while analyzing a 10-minute WAV, `SIGTERM`, and closing the socket, each end the worker with status 0, without replying, long before the analysis would have finished: the deadline only catches a worker that doesn't stop. (test: "Worker: stopping an analysis")
- [x] `[hardware]` **Stopping in time:** the same, timed from the signal, and from the close, to the worker's exit: under 100 ms on the Linux desktop and the MacBook. (test: "Worker: stopping an analysis in time")
- [ ] `[auto]` **Memory:** analyzing a 60-minute WAV of 44.1 kHz stereo (sparse, so mostly silence, with clicks written every 0.5 s) leaves the worker's peak resident memory (`ru_maxrss`, from `wait4()`) under 128 MiB, where holding the decoded track would take 1.2 GiB. It skips itself under a sanitizer, whose allocator holds freed memory. (test: "Worker: analysis streams")
- [x] `[hardware]` **How long one takes:** a worker with `--library`, at nice 10, analyzes a 6-minute 44.1 kHz stereo click track in WAV, from `Analyze` to `Analyzed`, in under 10 s on the Linux desktop and the MacBook. It's a baseline for step 8's check at full load, and for the 20-minute timeout. (test: "Worker: analysis time")

Messages and the segment (`messages_test.cpp`):

- [ ] `[auto]` **The new types:** each of the four, with every field at its limits, encodes and decodes back to itself, with its descriptor count and request ID; `decode()` refuses each value requirement 15 names, NaN and infinities included, with `BadField`. (test: "Messages: analyzing a file")
- [ ] `[auto]` **The segment's checks:** `read_analysis()` refuses a segment of another kind, one smaller than `kAnalysisSegmentSize`, a descriptor that isn't open, beats that don't increase, and a beat at or after `frames`, and accepts what a real job wrote. (test: "Analysis segment: what the client accepts")
- [ ] `[auto]` **Fuzzed:** the socket-protocol fuzz target and `ks_analysis_segment_fuzz` each run 1,000,000 inputs clean under the `fuzz` preset, and `ks_analyzer_fuzz` 50,000 (requirement 31); the last two's checks (`analysis_checks.h`) run on inputs of the test's own in every preset. (fuzz targets; test: "Analysis: the fuzz targets' checks")

The supervisor and `ks-library` (`supervisor_test.cpp`, `analyze_file_test.cpp`), with `ks_fake_analysis_worker`, a fake worker of this step's own, modelled on `specs/library-jobs/spec.md`'s, so that that step's tests stay as they are. Without `--library` it becomes the real `ks-worker`; with it, it takes a `ReadFile` or an `Analyze`, and does what the file says: it can be held until the test lets it go, answer with a given title or BPM, write beats that go backwards, send a NaN BPM, crash, hang, and, after answering, say so with a file and stay alive until the test lets it leave:

- [ ] `[auto]` **An analysis through the supervisor:** with the real worker, `AnalyzeFile` of a click-track WAV is answered with `FileAnalyzed` and a segment that `read_analysis()` accepts, equal to what `Analyzer` gives in the test's own process. (test: "Library jobs: analyzing a file")
- [ ] `[auto]` **One queue, one pool, one cap:** with held jobs, 8 reads and 8 analyses from one client are taken, and the 17th job of either kind gets `Unavailable`; with `--library-workers 2`, they start two at a time in the order they were asked for. (test: "Library jobs: reads and analyses share the queue")
- [ ] `[auto]` **The segment comes after the worker:** a fake worker that answers `Analyzed`, says so, and then stays alive until the test lets it leave: the client gets no answer for 500 ms while it lives, and gets `FileAnalyzed`, with the segment, once it has exited. (test: "Library jobs: an analysis is passed on once its worker has gone")
- [ ] `[auto]` **Failures:** a worker that crashes after its `Pong` gets `Refused`; one that sends an `Analyzed` with a NaN BPM gets `Refused` and is killed; with `--library-job-timeout 3000`, one that hangs gets `Refused`. In each case the supervisor holds no analysis segment afterwards (its descriptor count is back to where it was after a first good analysis, which opens `ks-worker.log` for good), and the job behind it runs. (test: "Library jobs: an analysis that fails")
- [ ] `[auto]` **The command:** `ks-library analyze-file` on the FLAC fixture and a click track prints requirement 28's lines, with the values `Analyzer` gives; with `--beats` and `--waveform`, every beat and point; a text file among them has its line on standard error, the others are printed, and the status is 1. (test: "ks-library analyze-file")
- [ ] `[auto]` **An invalid result:** a fake worker whose segment has beats that go backwards makes `analyze-file` print `invalid analysis: ` for that file, with status 1. (test: "ks-library analyze-file: an invalid result")
- [ ] `[auto]` **The command line:** `--beats` twice, `--waveform` twice, no file, an empty path, and `--library-dir` are usage errors, with status 2. (test: "ks-library analyze-file: the command line")

Everywhere:

- [ ] `[auto]` **The earlier steps' tests** all pass, changed only in two places: `specs/read-job/spec.md`'s "Messages: reading a file" takes 65,535, not 32, as a type that is never known; and `ks_library_args_fuzz` (`specs/library-core/spec.md`) accepts `analyze-file`, with a seed for it.
- [ ] `[auto]` **Every CI configuration:** all of the above pass on Linux in every preset, and on macOS arm64 in `debug`, `release`, `asan`, and `tsan`.
- [x] `[manual]` **Real music:** the maintainer runs `ks-library analyze-file` over about 20 tracks of known tempo, from several genres, on Linux and macOS, and checks the folded BPM against another DJ program's, and the first beat, with `--beats`, against the first kick in an audio editor. Disagreements are recorded for step 7, not fixed here.

## Out of scope

- **The database,** schema version 4, the waveform cache folder, flags for files that analysis refuses, re-analysis when a version is raised, and `ks-library analyze`: step 6b.
- **The BPM evaluation,** the synthetic set and GiantSteps, the default range's final value, and tuning: step 7.
- **Variable grids,** downbeats and bars, key detection, and replay gain tags: later.
- **Showing a waveform:** Phase 3.
- **Speed at full load:** one analysis on an idle reference machine is measured here, in the hardware tier; four at once while decks play is step 8's check. CI checks only that a job ends within its timeout.

## Open questions

None. The maintainer decided these on 2026-12-14, with the spec:

1. **The analysis job reports the audio hash** (requirement 18). Decoding reads every packet anyway, so hashing them costs little, and step 6b can store an analysis against the track whose audio was actually analyzed, even if the file changed after the scan.
2. **The waveform's bands** (requirement 10): Linkwitz-Riley crossovers at 250 Hz and 4 kHz, the peak of each band per point, one byte each, linear, at `rate / 100` frames a point. Mixxx splits at 600 Hz; 250 Hz keeps the kick and bass apart from the low mids. A linear byte leaves the display's curve to Phase 3, but gives nothing below about −48 dBFS.
3. **The provisional BPM range** (requirement 7) is 60 to 175, the maintainer's choice, rather than the octave from 87.5 to 175 first proposed. Since it's wider than an octave, folding moves only tempos outside it, and the beat tracker's choice stands inside it. Step 7 chooses the default. (It became 65 to 140 in step 7b: `specs/bpm-tuning/spec.md`, requirement 13.)
4. **The analysis timeout** (requirement 24) is 20 minutes, against a read's 5.
5. **The beats need no offset** (requirement 5), measured on 2026-12-14 with the click tracks of criterion "Click tracks", at 44.1, 48, and 96 kHz and 90 to 174 BPM: the median distance from a beat at `i × step` to its click was between −5.2 and +1.1 ms, inside half a step (5.8 ms), with no consistent sign. Each beat lies within about half a step of its click, since the detection function has one value a step. The same run found the 174 BPM clicks at 87.5 BPM, at every rate: half the tempo, which the range of 60 to 175 keeps. Step 7's evaluation scores that.
6. **The command's name** is `analyze-file`, since step 6b's `analyze` works on the library.
7. **Timing is checked in the hardware tier,** never in CI (the maintainer, 2026-12-14): the stop within 100 ms and the time of one analysis are `[hardware]` tests.
