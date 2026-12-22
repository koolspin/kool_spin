# Feature: The BPM evaluation (step 7a)

- **Status:** Approved by the maintainer on 2026-12-18. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 7 (ADR 0004 §9 and §11)
- **Built by:** interactive, since all of it is protected. Tuning the analyzer against it is step 7b, a loop with a spec of its own.

## Goal

Measure how often the analyzer finds a track's tempo, on two sets of tracks with known tempos, and fail CI when that gets worse. `ks_bpm_eval` analyzes each track of a set in its own process, scores the grids with the standard Accuracy1 and Accuracy2, and compares the scores with a baseline committed in the repository. A synthetic set, generated in the repository, runs on every pull request; GiantSteps Tempo, 664 previews of electronic dance music downloaded by a script, runs every night. Both baselines are recorded in this step; improving them is step 7b's.

## Context

- **ADRs that apply:**
  - **ADR 0004 §9:** two tiers (a synthetic set of drum patterns and click tracks on every pull request, GiantSteps every night), Accuracy1 and Accuracy2, a baseline file with each set's scores and each track's result, a run that drops either score by more than one point fails, an improvement updates the baseline under the maintainer's label, and the annotations, the generator, the scoring code, and the baseline are protected. If the audio can't be downloaded, the nightly job says so and fails.
  - **ADR 0004 §8:** the worker reports the grid as found; whoever shows or stores it folds it into a range, by default 60 to 175 BPM, provisionally, "chosen by the evaluation".
  - **ADR 0004 §11:** step 7 is interactive; then a loop tunes the analyzer.
  - **`CLAUDE.md`:** fuzz anything that parses outside input; timing is checked only in the hardware tier.
- **What exists:**
  - **The analyzer** (`specs/analysis-job/spec.md`): `ks::analysis::Analyzer`, which takes interleaved stereo float samples in blocks of any size and gives an `Analysis` whose `grid` is the BPM and first beat as found, or none with fewer than 4 beats. It uses qm-dsp's complex-domain detection function and `TempoTrackV2`, as the QM Vamp plugins and Mixxx do. `fold()` and `kDefaultBpmRange` are in `<ks/analysis/grid.h>`, and `kBeatsVersion` in `<ks/analysis/versions.h>`.
  - **The decoder** (`specs/decode-worker/spec.md`): `ks::decode::Decoder::open()` and `read()`, FFmpeg underneath, giving stereo float at the file's rate.
  - **Developer programs outside the process model:** `ks-tone`, `ks-harness`, and `ks-hash-check` link the libraries directly, and never talk to `kool_spin`. Test programs live beside their tests, like `ks_search_generator` and `ks_library_helper`.
  - **The synthetic library generator** of search (`tests/acceptance/search/generator.h`) is the precedent for a generator that decides what a criterion is measured against: written interactively, with the acceptance tests, and protected because it's under `tests/acceptance/`.
- **What was found on 2026-12-18, writing this spec:**
  - **Beatport's preview links are gone:** `geo-samples.beatport.com/lofi/<id>.LOFI.mp3` answers 404. The dataset's download script (updated 2025-03-19) now fetches from a copy at JKU (`https://www.cp.jku.at/datasets/giantsteps/backup/<id>.LOFI.mp3`) first, and Beatport only as a fallback. All 664 files are there, and their MD5s match the dataset's. This amends ADR 0004 §9 and its Consequences.
  - **Two sets of annotations:** the original (2015, from Beatport forum corrections), and a second (Schreiber and Müller, ISMIR 2018, crowdsourced tapping) in `annotations_v2/`. They differ by more than 4% on 121 of the 664 tracks. Three tracks have no tempo in the second (0.0).
  - **Licences:** the dataset's repository states none. The second annotations are published on Zenodo (record 3553625) under CC BY 4.0, which is compatible with GPL-3.0-or-later. ADR 0004's "CC BY-SA 4.0" is the GiantSteps *key* dataset's licence; this amends it.
  - **The analyzer today,** run over all 664 tracks with `ks-library analyze-file` (`release`, `kBeatsVersion` 1), scored against the second annotations (661 tracks): Accuracy1 36.9% and Accuracy2 54.2% folded into 60 to 175 (37.2% and 54.2% as found). Every track got a grid. Against the first annotations: 28.9% and 47.6%. Its commonest error isn't an octave: 212 tracks (32%) are found at about two thirds of their tempo (140 → 93.33, 174 → 116.7), the dotted-beat level of dubstep, drum and bass, and trap, and 63 at about four thirds; Accuracy2 accepts neither. 109 are found at half or twice. Accuracy1 by range, `[L, 2L]`: 32.5% at 70–140, 39.2% at 85–170, 45.5% at 87.5–175, 48.1% at 97.5–195 (the best). No range fixes the two-thirds errors, which is why choosing the default range waits for step 7b (requirement 22).

- **What the baselines found** (2026-12-18, `kBeatsVersion` 1, `release` on the Linux desktop):
  - **GiantSteps:** Accuracy1 36.76%, Accuracy2 54.01%, over 661 tracks (one track fewer right than above: it's found at 175.0004 BPM, printed as 175.00, which folds to 87.5). Every track was decoded and analyzed. Accuracy1 by range: 31.92% at 70–140, 39.33% at 85–170, 45.23% at 87.5–175, 48.11% at 97.5–195 (the best). 664 analyses take about a minute on 16 cores.
  - **The synthetic set:** Accuracy1 64.58%, Accuracy2 100.00%, grid 41.67%. Every track is found at its tempo or at half of it. The analyzer finds every `two-step` and `half-time` track at half its tempo (82 to 89, and 67 to 75 BPM), which the range of 60 to 175 keeps, so Accuracy1 counts them wrong. The 2-minute tracks are the ones with an intro or a breakdown without drums. Of the three drum patterns found at their own tempo, all 12 of the 30-second tracks have a right grid, and 3 of the 12 2-minute ones (`breakbeat-4`, `breakbeat-7`, and `downtempo-4`). Over all five drum patterns, 11 of the 20 2-minute tracks are off by 0.2% to 3.2% in tempo, at the level they're found at. Made again without those sections, every 2-minute track is found exactly. A section without drums usually throws the grid off, a lead for step 7b beside the two-thirds errors.
  - **A difference between platforms** (requirement 20), found by the maintainer's Mac and fixed on 2026-12-18: the grid score was 37.50% on Linux and 41.67% on macOS. The generator's phase, `fmod(0.13 + 0.29 × n, 1)`, should be 0 for each pattern's fourth track, but was just under 1 on Linux, where its drums so began almost a beat late; arm64's fused multiply-add gave 0. The phases are now worked out in whole hundredths of a beat, a test checks them, and the synthetic baseline is recorded again. The analyzer didn't change.

## Requirements

### Where it lives

1. **Everything this step adds is protected,** under `tests/acceptance/bpm-evaluation/`: the program, the scoring, the synthetic generator, the GiantSteps annotations and download script, the baselines, and the tests. A tuning loop changes the analyzer (`src/analysis/`); it can't change how it's measured. Nothing in `src/` changes in this step.

### The program

2. **`ks_bpm_eval`,** a test program (`add_executable`, not installed), links `ks::analysis` and `ks::decode`. It analyzes in its own process, like `ks-hash-check`: it doesn't start or talk to `kool_spin`.
3. **Usage:**
   ```
   ks_bpm_eval [options] synthetic
   ks_bpm_eval [options] giantsteps <audio-folder>
   ks_bpm_eval --help

   options:
     --jobs <n>         tracks analyzed at once, 1 to 64 (default: the logical cores)
     --baseline <file>  compare with this baseline (requirement 14)
     --write <file>     write the results, in the baseline's format
     --range <lo>-<hi>  the range the grids are folded into (default: 60-175)
     --only <name>      analyze only this track; repeatable
     --part <part>      analyze only this half of giantsteps: tuning or held-out
   ```
   (Amended in step 7b, `specs/bpm-tuning/spec.md`, requirements 12 and 13: `--part`, and a default range of the evaluation's own, `kEvaluationRange`, since the app's default is now 65 to 140.)

   A missing or unknown command or option, a repeated option other than `--only`, a value out of range, a `--range` that isn't `valid()`, an `--only` that names no track of the set, and an audio folder that isn't a directory are usage errors: one line on standard error starting `ks_bpm_eval: `, nothing on standard output, and status 2. `--only` with `--baseline` or `--write` is a usage error, since a part of a set can't be compared.

   A run prints, on standard output, its results in the results file's format (requirement 14), then the range table (requirement 22), then, with `--baseline`, the comparison (requirement 15).
4. **Analysis:** each track is analyzed by one `Analyzer`, given the samples in blocks of 4,096 frames. A GiantSteps track is decoded with `Decoder::open()` and `read()`; a synthetic track's samples come from the generator (requirement 9). `--jobs` threads take tracks in the set's order. The results, and so everything printed and written, don't depend on `--jobs`.
5. **A track that can't be analyzed** (a missing file, or one the decoder refuses or fails on) prints `failed <name>: <reason>` on standard error. The run goes on, the track counts as wrong, and the status is 1.

### Scoring

6. **The tempo scored** is the grid's BPM as found, folded into the range (`fold()`). A track with no grid is wrong.
7. **Accuracy1:** a track is right when the scored tempo `t` is within 4% of the annotated tempo `a`: `|t − a| ≤ 0.04 × a`. **Accuracy2:** right when `t` is within 4% of `a`, `2a`, `3a`, `a/2`, or `a/3`, each time of its own (`|t − k·a| ≤ 0.04 × k·a`). Each score is the percentage of the set's scored tracks that are right.
8. **On the synthetic set only, a third score, the grid:** a track is right when it's right by Accuracy1, its grid as found, with its BPM doubled or halved if that brings it within 0.1% of the true tempo, is within 0.1% of it, and every true beat from the first to the last lies within 10 ms of a line of that grid (`first_beat + i × 60 × rate / bpm`, for whole numbers `i`, negative ones included). This is what a DJ needs from a grid: a 4% tempo error drifts a beat off within 25 beats. GiantSteps has no beat annotations. (Amended while building: the grid is taken at the true tempo's level, since at half the tempo a grid has a line only every other beat.)

### The synthetic set

9. **The generator,** `synthetic.h`, makes each track's samples, true tempo, and true beats from a description, deterministically: its noise is a hash (SplitMix64's) of the track's name, the hit, and the frame, never from `<random>`, whose distributions differ between libstdc++ and libc++, so that it doesn't depend on how the track is split into reads either. A block is made a hit at a time, and each frame's sum is taken in the same order however the track is split. (Amended while building, from a running xorshift.) A track is made a block at a time, so the set never needs to be in memory at once.
10. **The tracks,** 48 of them, named `<pattern>-<n>`, such as `four-floor-3`. Six patterns, each at eight tempos spread over its range, with a fraction (none of them a whole number of BPM):

    | Pattern | Tempos | What it is |
    |---|---|---|
    | `clicks` | 60 to 180 | a 30 ms 1 kHz click on every beat |
    | `four-floor` | 118 to 135 | house and techno: a kick on every beat, a clap on 2 and 4, an open hi-hat on every off-beat, a bass line |
    | `breakbeat` | 125 to 140 | a kick on 1 and the "and" of 2, a snare on 2 and 4, closed hi-hats on every eighth |
    | `two-step` | 165 to 178 | drum and bass: a kick on 1 and the "and" of 3, a snare on 2 and 4, hi-hats on every eighth, a sub-bass |
    | `half-time` | 135 to 150 | dubstep and trap: a kick on 1, a snare on 3, hi-hat triplets on some beats; its true tempo is the full one (140, not 70), as GiantSteps annotates it |
    | `downtempo` | 80 to 100 | hip-hop: a swung kick and snare pattern, swung hi-hats |

    Across each pattern's eight tracks: the rate alternates between 44.1 and 48 kHz; the length between 30 s and 2 minutes; the first beat falls at a different phase of the beat; two tracks begin with 8 bars of a pad without drums, and two have a breakdown of 8 bars without drums in the middle; and a quiet noise floor (−60 dBFS) runs under every track. Each drum is a synthesized hit (a falling sine for kicks, filtered noise for snares, claps, and hi-hats), as in the analysis-job fixture's `make.sh`. The true beats are every beat of the tempo from the first beat to the end, through intros and breakdowns too.
11. **It's quick:** the set is an hour of audio. Measured on the Linux desktop (16 cores) on 2026-12-18: in `release`, 45 CPU-seconds, 3.4 s with `--jobs 16`; in `debug`, about 280 CPU-seconds, so about a minute and a half on CI's runners.

### GiantSteps

12. **The annotations,** `giantsteps/annotations.tsv`, one line per track, sorted by name: the name (`1030011.LOFI`), the tempo from the second annotations, and the MP3's MD5, separated by tabs, copied from the dataset's repository at commit `d51ab2422e76abacfaa86616a57054bc222ec9fd` by `giantsteps/import.sh`, which is committed with them. A `giantsteps/README.md` gives the source, the commit, the licence (CC BY 4.0, Hendrik Schreiber and Meinard Müller, "A Crowdsourced Experiment for Tempo Estimation of Electronic Dance Music", ISMIR 2018), and the papers to cite. The three tracks whose tempo is 0.0 are kept in the file and scored by neither score: the set has 661 scored tracks.
13. **The audio,** downloaded by `giantsteps/download.sh <folder>`: for each track, a file in the folder whose MD5 matches is kept; otherwise it's fetched from JKU's copy, and then from Beatport's link if that fails or doesn't match. One file at a time, with `curl`, retrying a failed transfer twice. A file that still doesn't match is deleted. It ends with a line `downloaded <n>, kept <n>, missing <n>`, and exits 1 if any is missing. `ks_bpm_eval giantsteps` reads `<id>.LOFI.mp3` from the folder, and doesn't check MD5s.

### Baselines

14. **The results file,** written by `--write`, and read by `--baseline`: text, a line each, fields separated by single spaces:
    ```
    kool_spin bpm-evaluation 1
    set <synthetic|giantsteps>
    beats-version <kBeatsVersion>
    range <lo> <hi>
    tracks <scored tracks>
    accuracy1 <percentage, two decimals>
    accuracy2 <percentage, two decimals>
    grid <percentage, two decimals>              (synthetic only)
    track <name> <annotated> <as found|none> <scored|none> <a1> <a2> [<grid>]
    ```
    One `track` line for each scored track, in name order, tempos with two decimals, and each `a1`, `a2`, and `grid` `1` or `0`. A results file is written whole, to a temporary file renamed into place.
15. **Comparing:** with `--baseline`, after its own results, the program prints, for each score, `<score>: <baseline> -> <run> (<difference>)`, then a line for each track whose Accuracy1, Accuracy2, or grid changed: `better <name>` if it's now right by more of them, `worse <name>` by fewer, and `changed <name>` by as many. The run **fails** (status 1, with `regression: <score> dropped by <n> points` on standard error) if any score is more than 1.00 point below the baseline's. It also fails, without comparing, if the baseline isn't for the same set, its range differs from the run's, or its scored tracks aren't the same names. A different `beats-version` is only noted: `the baseline is for beats version <n>`. An improvement passes, and prints `improved: record it with --write` (ADR 0004 §9: recording it needs the maintainer's label).
16. **A baseline file that's damaged** (a missing or repeated line, a field that doesn't parse, a percentage outside 0 to 100, a track line out of order, a line after the last track or a last line without its newline, or scores that aren't its tracks' scores) is refused with a line on standard error naming the line, and status 2. The baselines are the repository's own files, not outside input, so the reader is tested but not fuzzed.
17. **The two baselines,** `baseline/synthetic.txt` and `baseline/giantsteps.txt`, are written by `--write`, in `release` on the Linux desktop, at 60 to 175 (`kEvaluationRange`), and committed in this step.

### CI

18. **The synthetic gate, on every pull request:** a CTest test, "BPM: the synthetic set" (`ks_bpm_eval synthetic --baseline baseline/synthetic.txt`), registered only in builds without a sanitizer: `debug` and `release`, on Linux and macOS. Under a sanitizer the analyzer is already tested by the analysis-job tests and its fuzz target, and the set would take too long. Its deadline only catches a hang.
19. **The GiantSteps gate, every night:** a job in `.github/workflows/ci.yml`, "BPM / GiantSteps", on Linux, run with the stress jobs (on the schedule, and on `stress` dispatches). It configures `release`, builds `ks_bpm_eval`, restores the audio folder from the Actions cache (keyed on `annotations.tsv`'s hash), runs `download.sh`, saves the cache, and runs `ks_bpm_eval giantsteps <folder> --baseline baseline/giantsteps.txt --write results.txt`, uploading `results.txt` as an artifact whether or not it passes. If `download.sh` fails, the step says `can't download the GiantSteps audio` and the job fails; the synthetic gate is unaffected.
20. **macOS isn't in the nightly job:** one platform tracks the score. The synthetic gate runs on both, against the baseline recorded on Linux; floating-point differences between them could move a track, and the one-point allowance covers one track of GiantSteps (0.15 points) but not of the synthetic set (2.08 points), so a synthetic track that differs between platforms is a finding to resolve in this step, by making that track less borderline.

### The documents

21. **ADR 0004:** §9 says the audio comes from JKU's copy, since Beatport's links are gone, that the scores use the second annotations, under CC BY 4.0 (not CC BY-SA 4.0), and that the synthetic set has a grid score; §11 splits step 7 into 7a (this) and 7b (tuning); the Consequences' bullet on Beatport's links names JKU's copy. `docs/roadmap.md` ticks "A BPM accuracy baseline is recorded, and CI fails on regressions", and `CLAUDE.md`'s status records this step.
22. **The default range isn't chosen here:** `ks_bpm_eval` prints, after its scores, Accuracy1 for the ranges from 60–120 to 100–200, by steps of 2.5 BPM at the low end, so that the maintainer can choose. The default stays at 60 to 175 until step 7b has tuned the analyzer, since the tuning moves which tempo the tracker picks, and the best range with it.

## Acceptance criteria

The tests are in `tests/acceptance/bpm-evaluation/`. None starts `kool_spin`, so all of them run in a build loop's sandbox, except where noted. Nothing here is timed in CI.

Scoring (`scoring_test.cpp`):

- [ ] `[auto]` **Accuracy1 and Accuracy2:** for an annotated 100 BPM, 96 and 104 are right by both and 95.9 and 104.1 by neither; 200, 300, 50, and 33.4 are right by Accuracy2 only, and 150 (three halves) and 66.7 (two thirds) by neither; no grid is wrong by both. For 120 BPM, 240 folded into 60–175 is scored as 120. (test: "BPM: Accuracy1 and Accuracy2")
- [ ] `[auto]` **The grid score:** a grid at the true tempo whose first beat is 9 ms off is right, 11 ms off wrong; a grid 0.2% fast on a 2-minute track is wrong; a grid at half or twice the tempo, in phase, is right. (test: "BPM: the grid score")

Results and baselines (`baseline_test.cpp`):

- [ ] `[auto]` **Round trip:** results written with `--write` read back to the same values, byte for byte when written again. (test: "BPM: results round trip")
- [ ] `[auto]` **The one-point rule:** `compare()` with a baseline: a run 1.00 point lower in Accuracy1, Accuracy2, or the grid passes, 1.01 lower gives the regression line; a higher one is `improved`; each track that changed is listed as better or worse; a run whose set, range, or track names differ can't be compared; another beats version is only noted. (test: "BPM: comparing with a baseline")
- [ ] `[auto]` **Damaged baselines:** `parse_results()` refuses each damage of requirement 16, naming its line; and `ks_bpm_eval` given one exits with status 2 before analyzing anything, with that line on standard error. (tests: "BPM: a damaged baseline", "BPM: a damaged baseline is refused")

The synthetic set (`synthetic_test.cpp`):

- [ ] `[auto]` **Deterministic:** each track, made in blocks of 4,096 frames and made again in blocks of 100,000, gives the same samples, bit for bit, and so do its first 2 seconds made a frame at a time; 48 tracks, with the names, tempos, rates, lengths, intros, and breakdowns of requirement 10, and first beats at different phases. (test: "BPM: the synthetic set is deterministic")
- [ ] `[auto]` **The beats are where the drums are:** in each track's drum sections, every true beat that a pattern sounds a kick or click on begins a hit within 1 ms, measured by the signal's onset; and there's no hit between beats in a `clicks` track. (test: "BPM: the synthetic beats are true")
- [ ] `[auto]` **The jobs don't matter:** with eight tracks of the set named by `--only`, the output with `--jobs 1` and with `--jobs 8` is the same. (test: "BPM: the results don't depend on --jobs")

The program (`program_test.cpp`):

- [ ] `[auto]` **The command line:** each usage error of requirement 3 gives status 2, one line on standard error, and nothing on standard output. (test: "BPM: the command line")
- [ ] `[auto]` **GiantSteps, offline:** with an audio folder of three click-track WAVs at the annotated tempos of three GiantSteps tracks, named as their MP3s (the decoder goes by a file's contents, not its name), and `--only` for each, the program finds and scores them as the annotations say; the tempo found is the annotated one, or half or twice it, and Accuracy2 is right; a fourth track whose file is missing prints `failed <name>: `, is scored wrong, and the status is 1. (test: "BPM: GiantSteps files")

The gates:

- [ ] `[auto]` **The synthetic gate** passes against the committed baseline, on Linux and macOS, in `debug` and `release`. (test: "BPM: the synthetic set")
- [ ] `[manual]` **A broken analyzer fails it:** on a throwaway branch, the maintainer makes the grid's BPM 5% fast, and CI's synthetic gate fails on both platforms; then halves every BPM, and it fails again.
- [ ] `[manual]` **The nightly job:** a `stress` dispatch on this branch downloads the audio, passes against the committed baseline, and uploads its results; a second dispatch takes the audio from the cache; with the JKU URL broken on a throwaway branch, the job fails saying `can't download the GiantSteps audio`.
- [ ] `[manual]` **The baselines:** both are recorded on the Linux desktop in `release` (done by Claude on 2026-12-18, on the maintainer's desktop, from audio that `download.sh` verified), and the maintainer checks the scores and range table in this spec's Context.

## Out of scope

- **Tuning the analyzer,** and choosing the default range: step 7b, a loop against this evaluation.
- **Other datasets** (ACM Mirum, Ballroom, the maintainer's own music): ADR 0004 §9 chose GiantSteps.
- **Beat-level scores on real music** (F-measure, continuity): GiantSteps has no beat annotations.
- **Timing the evaluation:** none of it is a speed requirement.
- **Running the evaluation through `kool_spin`'s workers:** the worker runs the same `Analyzer` on the same decoded samples, which the analysis-job tests check.

## Open questions

None. The maintainer decided these on 2026-12-18, with the spec:

1. **The second annotations only** (Schreiber and Müller, 2018; requirement 12). They're the corrected set that recent papers report, and the only one with a stated licence. The first aren't scored.
2. **The grid score on the synthetic set** (requirement 8), at 10 ms and 0.1%: it's the score that says whether a grid is usable, which tempo scores don't.
3. **The synthetic gate runs only without sanitizers** (requirement 18): under them, the analyzer is already tested by the analysis-job tests and fuzzed.
4. **Step 7b, tuning, has a spec of its own,** after this step merges: a loop changes `src/analysis/`, raising `kBeatsVersion`, aiming at a better GiantSteps Accuracy1 with no score worse, and starting from the two-thirds errors. The maintainer provides the audio folder, since the loop's sandbox reaches only GitHub. It also chooses the default range (requirement 22).
5. **No disagreements were recorded** by step 6a's real-music check, so nothing from it becomes a synthetic pattern or a lead for step 7b.
