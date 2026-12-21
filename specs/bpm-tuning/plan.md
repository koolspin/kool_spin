# Plan: bpm-tuning

Written by the planning pass from `spec.md`. Each build pass takes the first unchecked task, ticks it when every check passes, and adds a note beneath it. A failed attempt is recorded as a note; three failed attempts on one task mean the loop writes `BLOCKED.md`.

Tasks 1 and 2 add the method as pure functions with their own tests, unused by the analyzer, so no result changes. Task 3 switches the analyzer to them and raises the version. Tasks 4 to 6 are the tuning tasks of requirement 8. Requirements 11 to 14 are already done; 15 is the maintainer's, after the loop.

## Tasks

- [x] 1. **The onset function and the tempo** (requirements 1, 2, and 5). (advances: **The tuning half**, **Slow tracks aren't doubled**, **The synthetic set**)
  - A private header and source, `src/analysis/tempo.h` and `tempo.cpp`, added to `ks_analysis` in `src/analysis/CMakeLists.txt`, in namespace `ks::analysis`. Every function takes the detection function as a span, and the steps per second, `rate / step`.
  - `onsets()`: the detection function less its local mean over 0.4 s, with what falls below 0 set to 0. Use a running or prefix sum, so that it's linear.
  - `autocorrelation()`: over the whole track, of the onset function less its mean, normalized so that lag 0 is 1, for the lags that 8 periods at 60 BPM need and no more (about 690). It's empty if lag 0 isn't above 0 and finite.
  - `choose_tempo()`: requirement 2's score and weight over 60 to 200 BPM in steps of at most 0.1%, returning the period in steps, or nothing if no score is above 0. A lag past the end of the autocorrelation counts as 0. The constants are named, in one place, for tasks 4 to 6.
  - Subtracting the whole track's mean matters (requirement 2): without it, the tuning half's Accuracy2 is 94.30%, and "the tuning half" and "slow tracks" both fail.
  - Unit tests in a new `tests/analysis/tempo_test.cpp`: a target `ks_analysis_tests` in `tests/CMakeLists.txt`, linking `ks::analysis`, with `src/analysis` as a private include directory, as `ks_library_tests` does for its own. On made-up onset trains: the right tempo at several tempos and at the steps per second of 44.1 and 48 kHz; a dotted pattern isn't found at two thirds or four thirds; empty, one value, all 0, constant, and very large values give nothing or something finite.
  - Pass 1: done as described; nothing calls the new functions yet, so no result changes. The tempos tried are in equal ratios, and lags are interpolated linearly. The dotted-pattern test fails if `kPenalty` is 0. 489 of 661 acceptance tests pass in `debug`, the same ones as before: of the 172 that fail, 4 are "BPM tuning: …", and the other 168 start `kool_spin`. One test outside the acceptance tests, "Supervisor signals: none interrupts real-time code", also fails in the sandbox in every preset, on the same refused socket. In unit tests, write `CHECK(!x)`, not `CHECK_FALSE(x)`, around loops, or lint fails.
- [x] 2. **The grid fitted to the onsets** (requirements 3 and 5). (advances: **The synthetic set**)
  - `src/analysis/grid_fit.h` and `grid_fit.cpp`, private too: given the onsets, the chosen period, the steps per second, the step, and the track's frames, it returns the grid that collects the most onset among periods within 1.5% of the chosen one, and their phases, or nothing outside the bounds of requirement 3. The "fewer than 4 beats" bound is task 3's, because it counts the beats.
  - Suggested search, linear in the track's length: for each candidate period, fold the onsets once into phase bins of a fraction of a step, a quarter of a step or less, sharing each value between its two nearest bins, smooth the bins around the circle as requirement 3 says, and keep the best smoothed bin. Then refine, with the same smoothing and a parabola through the best bin and its neighbours for the phase, down to 0.002% in period and a small fraction of a step in phase. The coarse periods must be close enough that the last beat moves by no more than about a step from one to the next, or the true peak falls between them; at 0.002% that holds for tracks up to about 10 minutes, and 1,500 periods is the most the ±1.5% needs. Don't go finer for longer tracks: the cost would grow with the square of the length.
  - The smoothing isn't optional: a prototype that kept the best single bin scored 54.17% on the synthetic grid at 60–180, against 89.58% with it.
  - Number grid lines from the phase by multiplying, not by adding the period repeatedly. The first beat is the earliest line at or after frame 0, at `index × step`, with no offset, as the beats are.
  - Unit tests in `tests/analysis/grid_fit_test.cpp`: the period and phase recovered to the required precision from a chosen period that's up to 1% off, for tracks of 30 s and 6 minutes; the same with a third of the track silent in the middle, and with weaker off-beats; the BPM and first-beat bounds; empty, all-0, and very short onsets.
  - A fuzz target, `ks_tempo_fuzz` (requirement 5): a header in `tests/analysis/` turns bytes into a detection function of up to a few thousand values, NaN and infinities left out as the analyzer leaves them out, by repeating a short input, runs `onsets()`, `autocorrelation()`, `choose_tempo()`, and the grid fit on it, and checks that what they give is finite and in range. `tests/analysis/tempo_fuzz.cpp` calls it, registered with `ks_add_fuzz_target()` in `tests/CMakeLists.txt` (which needs `include(KsFuzz)`), and an ordinary unit test runs the same checks on a few fixed inputs, so that every preset compiles them. Choose `RUNS` so that it takes about a minute, and run it: `cmake --preset fuzz && cmake --build --preset fuzz --target ks_tempo_fuzz && ctest --preset fuzz -R ks_tempo_fuzz`.
  - If this goes well past 200 lines, commit the fuzz target as a task of its own, added here.
  - Pass 2: done, fuzz target included; nothing calls `fit_grid()` yet, so no result changes. The search uses bins of a quarter of a step, and the refinement, a parabola through three periods well apart, uses bins of a sixteenth: with a quarter there too, the period was off by up to 0.003% in 30 s tracks. The fuzz target makes at most 2,048 values, not "a few thousand", and runs 3,000 inputs, in about 58 s. The same 489 of 661 acceptance tests pass in `debug`, and the same one other test fails in the sandbox (see pass 1's note). `fit_grid()` in `grid_fit.h` has the name of the old one in `analyzer.cpp`, which task 3 removes.
- [x] 3. **The analyzer uses them** (requirements 3, 4, 5, and 7). (advances: every `[auto]` criterion; all of `tests/acceptance/bpm-tuning/` should pass)
  - In `src/analysis/analyzer.cpp`: `finish()` completes the detection function, finds the onsets, the tempo, and the grid, and gives `calculateBeats()` the raw detection function, as today, with the grid's period for every value. Keep the trimming to where there is music, the minimum of 641 values, and the whole, increasing, in-range beats. Drop the grid if fewer than 4 beats are left. With no tempo there are no beats and no grid.
  - Remove `calculateBeatPeriod()`'s call, the old `fit_grid()`, `median()`, and the constants that only they use.
  - `kBeatsVersion` becomes 2 in this same commit. Bring the comments of `analyzer.h`, `versions.h`, and `analyzer.cpp` in line.
  - Unit tests in `tests/analysis/`: the grid's BPM and the beats' spacing agree; a track of full-scale noise, one of samples near the largest float, and one click in a minute of silence give finite, in-range results. These matter because the analyzer's fuzz target has inputs too short to reach the new code; `ks_tempo_fuzz`, from task 2, does.
  - Besides the usual checks, run the analyzer's fuzz target: `cmake --preset fuzz && cmake --build --preset fuzz --target ks_analyzer_fuzz && ctest --preset fuzz -R ks_analyzer_fuzz`.
  - Record the scores in the table below, as "the method". If they miss an acceptance target, compare with the spec's prototype figures and look for a mistake in the method before changing any constant.
  - Pass 3: done as described, with no constant changed; the scores, in the table, are within 0.33 points of the prototype's. 493 of 661 acceptance tests pass in `debug`, all 19 BPM ones among them, "BPM tuning: …" included: the 168 that fail are the same ones that start `kool_spin`. Both fuzz targets pass. The usual one other test fails in the sandbox (see pass 1's note). `Analyzer::State::grid()` finds the grid before the beats, and `beats()` takes its BPM; for tasks 4 to 6, the detection function is still the only input to both.
- [x] 4. **Tuning: tracks found at twice their tempo** (requirement 8, first lead). (advances: **The tuning half**, **Slow tracks aren't doubled**)
  - From the tuning half's track lines, list the tracks whose found tempo is about twice the annotated one, and look for what separates them from tracks that are right: for example, the autocorrelation at the period against that at twice the period, or the onsets on alternate beats. The spec found that only moving the weight's centre swaps this error for halved tempos.
  - Keep or revert by the rule in **Measuring**, below.
  - Pass 4: tried and reverted; the source is unchanged. At 60–180, 49 tracks are wrong: 29 at twice their tempo, 6 at half, 3 found just above the range and folded, and 11 others (task 6's groups). Of the 29, 18 are annotated at 84 to 88 BPM, and 68 more tracks annotated at 169 to 175 are found there and right.
  - Four features were compared by eye, on tracks found at 138 BPM or more: the onset on alternate beats (weaker over stronger), `A(p) / A(2p)`, `A(p/2) / A(p)`, and `(A(p) + A(3p)) / (A(2p) + A(4p))`. None separates the doubled tracks from the right ones, alone or in the pairs looked at.
  - The one idea scored: halve the tempo if `A(p/2)` isn't above 0 and `A(p) + A(3p)` is under 0.75 of `A(2p) + A(4p)`, at two settings, from 138 BPM up and from 160 up. Both lowered the tuning half's Accuracy1 at 60–180, and the first the synthetic scores too (table below), so the other runs were skipped. The user's range (requirement 16) is what settles these tracks.
  - The same 493 of 661 acceptance tests pass in `debug`, and the usual one other test fails in the sandbox (see pass 1's note). For tasks 5 and 6: `ks_bpm_eval` prints tracks in order, and its track lines show the grid's BPM, so a scratch build that reports a feature's value as the BPM (within 10 to 1,000) puts it beside the annotation in one 28 s run.
- [x] 5. **Tuning: frequency bands** (requirement 8, second lead). (advances: **The tuning half**)
  - The detection function split into bands, each with its own autocorrelation, combined before the score. It must still stream, give bit-identical results for any block size, and leave qm-dsp unchanged, so the bands need detection functions of our own, or filtered copies of the mono mix with a `DetectionFunction` each. The prototype's six bands gave about 1 point at 60–175 and nothing at 90–180, so expect to revert it. If it's kept, note what it adds to the analysis time.
  - If the kept change would exceed about 200 lines, commit the band split first, unused, as a task of its own added here.
  - Pass 5: tried and reverted; the source is unchanged. Six bands (split at 200, 400, 800, 1,600, and 3,200 Hz), each with an onset function of our own: the sum of the rises in the magnitudes of the band's bins from one window to the next. qm-dsp's `getSpectrumMagnitude()` gives the magnitudes after each window, so the bands need no FFT of their own. Each band's autocorrelation was normalized, and their mean replaced the whole signal's, or was averaged half and half with it, before the score. The grid was still fitted to the whole signal's onsets.
  - Four settings were scored: plain magnitudes or `log(1 + magnitude)`, each with the bands alone or half and half. The best, plain and half and half, gained 0.64 points of Accuracy1 at 60–180, under the 1.00 needed, and lost 0.32 of Accuracy2. All four lost Accuracy2 (table below), so the runs at 60–175 were skipped.
  - The same 493 of 661 acceptance tests pass in `debug`, and the usual one other test fails in the sandbox (see pass 1's note).
- [x] 6. **Tuning: a lead from the tuning half's own errors** (requirement 8, third lead). (advances: **The tuning half**)
  - Sort the tracks still wrong into groups (twice, half, just outside the range, two or four thirds, other), and try the most promising idea that tasks 4 and 5 didn't. Say in the note why it was chosen. If nothing is worth trying, say so with the groups' counts, and tick it.
  - Pass 6: tried and reverted; the source is unchanged. At 60–180, 49 tracks are wrong: 29 at twice their tempo, 6 at half, 3 just above the range and folded, 6 at four thirds, 1 at two thirds, and 4 others.
  - The idea: penalize `A(8p/3)` too. Four thirds is the largest group that tasks 4 and 5 didn't aim at, and big enough to gain the 4 tracks needed. At four thirds of the true tempo, `4p/3` is the true beat and is penalized, but the true half bar, `8p/3`, isn't.
  - Three settings were scored: `8p/3` added at 0.5 and at 1.0, and at 0.5 in place of `2p/3`. The best, 1.0, gained 0.32 points of Accuracy1 at 60–180, under the 1.00 needed, and all three lost 0.32 of Accuracy2 (table below), so the other runs were skipped. At 1.0, two of the six and the one at two thirds were put right by Accuracy2, and four tracks that had been right, or at twice or half their tempo, moved to unrelated tempos.
  - The same 493 of 661 acceptance tests pass in `debug`, and the usual one other test fails in the sandbox (see pass 1's note). For the finishing pass: that test and the 168 that start `kool_spin` can't pass in the sandbox (`CLAUDE.md`, "Build and test"), so the complete suite can't either.

## Measuring

Used by tasks 3 to 6. Build `release` for it; a `debug` run of the tuning half takes several times as long:

    cmake --preset release && cmake --build --preset release --target ks_bpm_eval

The runs, each at 60–175 and at 60–180 (`--range`):

    build/release/tests/acceptance/bpm-evaluation/ks_bpm_eval --part tuning --range 60-180 giantsteps ../../../.cache/kool_spin-bpm/tuning
    build/release/tests/acceptance/bpm-evaluation/ks_bpm_eval --range 60-180 synthetic

- **Never analyze the held-out half:** no `--part held-out`, no `giantsteps` run without `--part tuning`, and no `download.sh`. Don't look for its audio.
- **A tuning change is kept** only if the tuning half's Accuracy1 at 60–180 rises by at least 1.00 point over the last kept row, no other score in the row falls, and every acceptance test that passed still passes.
- **Otherwise it's reverted:** restore the source, and commit only the plan, with the task ticked and what was tried and scored in its note. A lead that doesn't pay is a finished task, not a failed attempt.
- **Each tuning task gets one idea and a handful of settings,** not a sweep: every extra setting tried makes it likelier that the gain is only these 316 tracks. The note says how many were tried.
- **No range changes** (requirement 10), and `kBeatsVersion` stays 2.

| State | Tuning A1, 60–175 | Tuning A1, 60–180 | Tuning A2, 60–175 | Tuning A2, 60–180 | Synthetic A1, 60–175 | Synthetic A1, 60–180 | Synthetic A2 (both) | Synthetic grid, 60–175 | Synthetic grid, 60–180 | Kept |
|---|---|---|---|---|---|---|---|---|---|---|
| Version 1 (planning pass) | 37.66 | 37.97 | 56.96 | 56.96 | 64.58 | 64.58 | 100.00 | 41.67 | 41.67 | – |
| The spec's prototype, for comparison | 81.33 | 84.81 | 96.52 | – | 85.42 | – | 100.00 | 85.42 | – | – |
| The method (task 3) | 81.65 | 84.49 | 96.52 | 96.52 | 85.42 | 89.58 | 100.00 | 85.42 | 89.58 | yes |
| Halved by rule, from 138 BPM up (task 4) | not run | 83.54 | not run | 96.52 | not run | 83.33 | 100.00 (60–180) | not run | 83.33 | no |
| Halved by rule, from 160 BPM up (task 4) | not run | 84.18 | not run | 96.52 | not run | not run | not run | not run | not run | no |
| Six bands, plain, alone (task 5) | not run | 84.49 | not run | 95.57 | not run | not run | not run | not run | not run | no |
| Six bands, plain, half and half (task 5) | not run | 85.13 | not run | 96.20 | not run | 89.58 | 100.00 (60–180) | not run | 89.58 | no |
| Six bands, log, alone (task 5) | not run | 81.96 | not run | 92.41 | not run | not run | not run | not run | not run | no |
| Six bands, log, half and half (task 5) | not run | 84.81 | not run | 95.25 | not run | not run | not run | not run | not run | no |
| Penalty also at `8p/3`, 0.5 (task 6) | not run | 84.49 | not run | 96.20 | not run | not run | not run | not run | not run | no |
| Penalty also at `8p/3`, 1.0 (task 6) | not run | 84.81 | not run | 96.20 | not run | not run | not run | not run | not run | no |
| Penalty at `8p/3` instead of `2p/3`, 0.5 (task 6) | not run | 84.49 | not run | 96.20 | not run | not run | not run | not run | not run | no |

## Decisions

Readings of ambiguous requirements, and why each was chosen.

- **The local mean's window** is centred on the value, and cut short at the track's ends: a trailing one would treat a rise and a fall differently.
- **The autocorrelation** is the plain sum of products, of the onset function less its mean, divided by lag 0's, not corrected for the shorter overlap at long lags. That's the plain reading of "normalized so that `A(0)` is 1", and the difference is small in a whole track.
- **`calculateBeats()` gets the raw detection function,** not the onsets, and the grid's period as a fraction, not rounded to whole steps: requirement 4 says "as today, given the grid's period".
- **No tempo means no beats:** if no tempo scores above 0, there's no period to give `calculateBeats()`. Falling back to a made-up one would report beats in a track with no rhythm.
- **The 641-value minimum stays.** It came from `calculateBeatPeriod()`, but `specs/analysis-job/spec.md` requirement 5 still states it, and requirement 4 keeps the beats as today.
- **"Lowers no other score"** covers Accuracy1 and Accuracy2 on the tuning half and the synthetic set, and the synthetic grid, at both ranges.

## Learnings

What a later pass, or the maintainer, should know.

- **Where things stood at planning** (`debug`): "the tuning half", "slow tracks", "the synthetic set", and "the version" fail; "beats follow a changing tempo" and "the evaluation's range" pass, and so do all eight "Analysis: …" analyzer tests and "BPM: the synthetic set". Those that pass must stay passing at every commit.
- **The tuning folder works in the sandbox:** the tests and `ks_bpm_eval` read it, and all 316 tracks decoded. `ls` on it is refused, which doesn't mean it's missing. The shell expands neither `$HOME` nor `~` reliably here, so give the path relative to the worktree, as above. Never write a full path from this machine into a file: the repository is public.
- **How long the runs took:** 28 s for the tuning half in `release`, 3 s for the synthetic set. In `debug`, "the tuning half" and "slow tracks" took 2.5 minutes together. Each uses every core, so don't run two at once.
- **The synthetic set has almost no slack:** at 60–175, `clicks-8` (179.48 BPM), `two-step-7` (175.69), and `two-step-8` (177.84) can't be right, because their true tempos fold to half. With the prototype's four doubled slow tracks, that leaves 41 of 48, and the test needs 40.
- **The analyzer's fuzz target can't reach the new code:** its inputs are at most 4,096 bytes by default, a few detection-function values, and beats need 641. `ks_tempo_fuzz` (task 2) covers it instead, by calling the new functions directly.
- **Changed after planning,** by the maintainer and Claude: the mean in task 1, the smoothing and the fuzz target in task 2, and three analysis-storage tests that assumed `kBeatsVersion` 1. With those, the prototype at version 2 passes every test in `release`.
- **Tests that start `kool_spin` fail in the sandbox** (`CLAUDE.md`, "Build and test"). None of this feature's acceptance tests do.
- **How to run the checks faster** (pass 1): the acceptance tests take about 35 minutes one at a time in `debug`. Run all but the BPM tests with `ctest --preset debug -L acceptance -E "^BPM" -j 4`, then the BPM tests, which use every core, with `-R "^BPM"`. The other tests take under a minute a preset with `-j 4`, and `asan` and `rtsan` can run at the same time. `tools/lint.sh` takes 10 minutes or more, and reads `build/debug`'s compile commands, so configure `debug` after adding a file. Pipe lint through `grep -A8 "error:\|^lint:"`, not `tail`: its errors are far from the end, and a second run costs as long again. It rejects `!(x >= a && x <= b)`; use a small `in_range()` instead, which NaN fails too. Don't run `ctest -N` in a build folder whose tests are running: it replaces their log. (Pass 3: run lint as `tools/lint.sh --fix`, so that formatting errors don't cost a second run. The fuzz targets can run beside the `debug` tests. Pass 6: on 16 threads, the acceptance tests other than BPM took 3 minutes with `-j 14`, with the same results as with `-j 8`.)
