# Feature: Tuning the BPM analyzer (step 7b)

- **Status:** Approved by the maintainer on 2026-12-20. Protected: build loops can't change it.
- **Roadmap:** Phase 2, step 7b (ADR 0004 §8, §9, and §11)
- **Built by:** loop, after this spec, its acceptance tests, and the changes of requirements 11 to 14 are made interactively

## Goal

Find the right tempo for most electronic dance music, and give a track with a right tempo a grid that stays on the beat from start to end. The analyzer chooses one tempo from the whole track, instead of from windows of about 6 seconds, and fits one grid to the whole track, instead of to the longest run of detected beats.

## Context

- **ADRs that apply:**
  - **ADR 0004 §8:** a constant grid, a BPM and a first beat. The detected beats are stored too, so that variable grids can come later. A change in an analyzer's output raises its version. The grid is reported as found; whoever shows it folds it.
  - **ADR 0004 §9 and §11:** the evaluation, its sets, scores, and baselines are protected. A loop tunes the analyzer against them, and the default BPM range is chosen from its results.
- **What exists:**
  - **The analyzer** (`src/analysis/analyzer.cpp`, `specs/analysis-job/spec.md` requirements 5 and 6): qm-dsp's complex-domain detection function, one value every 11.6 ms; `TempoTrackV2::calculateBeatPeriod()`, then `calculateBeats()`; and `fit_grid()`, which fits a line to the longest run of evenly spaced beats.
  - **The evaluation** (`specs/bpm-evaluation/spec.md`): `ks_bpm_eval`, its synthetic set of 48 tracks and GiantSteps' 661, and their baselines at `kBeatsVersion` 1.
- **Why it's wrong today:**
  - `calculateBeatPeriod()` weights tempos around 120 BPM, and chooses among them from windows of 512 values (about 6 s). Of the 661 tracks, 212 are found at about two thirds of their tempo.
  - A section without drums breaks the beats' run, or shifts them within it, so the line fitted to them is off.
- **The experiments of 2026-12-20,** in throwaway code, saved with their results on the maintainer's Linux desktop in `~/.cache/kool_spin-bpm/prototype-2026-12-20/`:
  - **The split:** the 661 scored tracks were divided before any result was looked at, by the first hex digit of the MP3's MD5: 0 to 7 is the *tuning half* (316 tracks), 8 to f the *held-out half* (345). Everything below was tried on the tuning half only. All that has been computed on the held-out half is version 1's scores, from the committed baseline.
  - **The method** of requirements 1 to 4, put into the real `Analyzer`:

    | Set | Score | Version 1 | Prototype |
    |---|---|---|---|
    | GiantSteps, tuning half | Accuracy1, 60–175 | 37.66% | 81.33% |
    | GiantSteps, tuning half | Accuracy2 | 56.96% | 96.52% |
    | GiantSteps, held-out half | Accuracy1, 60–175 | 35.94% | not run |
    | GiantSteps, held-out half | Accuracy2 | 51.30% | not run |
    | Synthetic | Accuracy1 | 64.58% | 85.42% |
    | Synthetic | Accuracy2 | 100.00% | 100.00% |
    | Synthetic | Grid | 41.67% | 85.42% |

  - **It's the method, not the constants:** of 50 settings tried on the tuning half, 49 gave an Accuracy2 of 94.6% to 97.2%, and 49 an Accuracy1 of 84.5% to 86.7% at their best octave range. What removed the two-thirds errors was the penalty of requirement 2: without it, Accuracy2 was 79.43%.
  - **What's left wrong** on the tuning half, at 60–175: 25 tracks at twice their tempo and 6 at half; 17 whose tempo was found, just above 175, and folded down; and 11 others.
  - **The default range:** Accuracy1 on the tuning half, by range:

    | Range | Prototype | Range | Prototype |
    |---|---|---|---|
    | 60–175 (today's) | 81.33% | 85–180 | 84.81% |
    | 60–180 | 84.81% | 90–180 | 85.76% |
    | 70–180 | 84.81% | 92.5–185 | 86.08% |

    The top matters: drum and bass is often annotated at 175 or a little above. The bottom hardly does here, because the set is mostly fast.
  - **Slow tracks are doubled, unless the range stops it:** of the tuning half's 37 tracks under 100 BPM, the prototype finds 30 at twice their tempo, so at 60–180 only 5 are right. The weight of requirement 2 favours tempos near 130, and GiantSteps, being mostly fast, rewards that. Moving its centre to 110 only moves the error: 86 tracks of the half are then found at half their tempo. Folded into 65–130, 35 of the 37 are right with the same grids. No default suits both hip-hop and drum and bass; the DJ's own range does (requirement 16).
  - **It breaks one protected test,** "Analysis: golden results", which pins version 1's beats and grid (requirement 11). The other analysis-job, analysis-storage, and BPM tests that ran, "Analysis storage: killed mid-run" among them, all passed at version 1. (Added after planning: at version 2, three analysis-storage tests failed too, since they assumed version 1; requirement 11 has the change. With it, the prototype passes the whole `release` suite.)
  - **Four synthetic tracks got worse:** `clicks-1` and `-2` and `downtempo-1` and `-2`, from 60 to 83 BPM, are found at twice their tempo. The set's scores still rise.
  - **Beats on a changing tempo:** with one period for the whole track, every beat still lay on a click for drifts of 120 to 126 and 110 to 130 BPM over 2 minutes, a wander of ±2%, and a step from 120 to 128. For a step from 90 to 140, 67% did, against version 1's 98%.

## Requirements

### The method

1. **The onset function** is qm-dsp's detection function, as today, with its local mean over 0.4 s subtracted and what falls below 0 set to 0. The whole track is used, in `finish()`, so the result still doesn't depend on how samples are split into blocks.
2. **The tempo** is chosen from `A`, the autocorrelation over the whole track of the onset function less its mean, normalized so that `A(0)` is 1, and interpolated between lags. For each tempo from 60 to 200 BPM, in steps of at most 0.1%, with `p` its period:
   - the score is `A(p) + A(2p) + A(4p) + A(8p) − 0.5 × (A(2p/3) + A(4p/3))`, and at least 0. The first four are how well the track repeats at a beat, half a bar, a bar, and two bars; a tempo at two thirds or four thirds of the true one loses by the last two;
   - without subtracting the mean, every lag gains the same amount, and the weight decides more often: the tuning half's Accuracy2 falls to 94.30%, below the target. (Added after planning: the prototype did it, and this didn't say so.)
   - it's multiplied by a log-normal weight, `exp(−½ (log₂(bpm / 130) / 0.6)²)`, which settles between a tempo and its double.

   The constants are where the loop starts, and it may change them (requirement 8).
3. **The grid** is fitted to the onset function of the whole track, not to the beats: of the periods within 1.5% of the chosen one, and their phases, it's the pair whose grid lines collect the most onset, found to 0.002% in period and to less than a step in phase. A line collects the onset around it, not only at it, weighted by a Gaussian with a standard deviation of about 0.6 of a step (7 ms), since an onset's energy is spread over neighbouring steps. (Added after planning: with the best single bin, a quarter of a step wide, instead, the synthetic grid score at 60–180 was 54.17%, against 89.58%.) Its bounds are as today: no grid with fewer than 4 beats, a BPM outside 10 to 1,000, or a first beat after the end.
4. **The beats** come from `calculateBeats()` as today, given the grid's period throughout, and trimmed to where there is music as today. `calculateBeatPeriod()` is no longer called.
5. **Bounds:** no input makes it loop without end, index outside its data, or give a value that isn't finite. Its working memory grows linearly with the track's length. A fuzz target calls the tempo and the grid fit directly, with detection functions long enough to have beats. (Amended after planning: the analyzer's own target has inputs too short to reach them.)
6. **Nothing in `third_party/` changes,** and no dependency is added.
7. **`kBeatsVersion` becomes 2,** in the first commit that changes a result, and stays 2 to the end of this step: no version between is released. `ks-library analyze` then analyzes every track again.

### Tuning

8. **After the method is in, up to three tuning tasks,** each trying one lead, and recorded in the plan with its scores before and after:
   - tracks found at twice their tempo, the largest group left;
   - the detection function split into frequency bands, each with its own autocorrelation: the prototype's six bands gave about 1 point of Accuracy1 at 60–175, and nothing at 90–180;
   - a lead that the loop finds in the tuning half.

   A change is kept only if it raises the tuning half's Accuracy1 at 60–180 by at least 1 point and lowers no other score of requirement 9. Otherwise it's reverted, and the plan records what it gave.
9. **What the loop measures with:** `ks_bpm_eval synthetic`, and `ks_bpm_eval --part tuning giantsteps <folder>`, at the ranges 60–175 and 60–180. **It never analyzes the held-out half.** Its audio folder, `~/.cache/kool_spin-bpm/tuning/`, holds the tuning half only, and the maintainer keeps the other out of its reach.
10. **The loop changes no range:** neither `kDefaultBpmRange` nor the evaluation's (requirement 13).

### Before the loop, interactively

11. **"Analysis: golden results"** compares the exact beats and grid only when `kBeatsVersion` is the version they were recorded at. At any other, it checks them against the fixture's truth: a grid within 0.05 BPM of 126, or of half or twice it, and at least 95% of the beats within 20 ms of a line of the fixture's true grid at half-beat spacing. So a change without a new version still fails, and a new version can be built before its values are recorded. Loudness and the waveform are always compared exactly. The analysis-storage tests follow the versions in `<ks/analysis/versions.h>`: the fake worker answers with them, and a raised version is one above. (Added after planning.)
12. **`ks_bpm_eval --part tuning|held-out`** keeps only that half of GiantSteps, by the rule above. With `synthetic`, `--only`, `--baseline`, or `--write` it's a usage error, as `--only` with a baseline is.
13. **The default range becomes 65 to 140 BPM** (the maintainer, 2026-12-20), and the evaluation keeps its own:
    - `kDefaultBpmRange` is 65 to 140. "Analysis: folding a grid" checks the new range.
    - `ks_bpm_eval` scores at 60 to 175 unless `--range` says otherwise, from a constant of its own instead of `kDefaultBpmRange`. At 65 to 140, a track annotated above about 145 BPM is always shown at half its tempo, so it could never be right by Accuracy1: 99 of the tuning half's 316 tracks, and 12 of the synthetic set's 48. The committed baselines stay as they are.
14. **The documents:** `specs/analysis-job/spec.md` requirements 5 and 6 and ADR 0004 §8 say that the grid is fitted to the whole track's onsets, and the beats follow its tempo; and that the default range is 65 to 140, the maintainer's choice.

### After the loop, interactively

15. **The maintainer and Claude:**
    - run the held-out half once, and record its scores here;
    - record version 2's golden values, and both baselines, at the evaluation's range;
    - run the hardware tier, and update `CLAUDE.md` and the roadmap.

### The user's range

16. **The range is each user's setting** (ADR 0004 §8), and the maintainer wants it on the app's settings page: hip-hop must not be shown at twice its tempo to a DJ who plays hip-hop. This step keeps that possible, and doesn't build it:
    - the grid is stored as found, and folded only when it's shown, so changing the range takes effect at once, without analyzing again;
    - a range is at least an octave wide, so every tempo has a place in it. In a range of exactly an octave, the range alone decides between a tempo and its double. In a wider one, the analyzer's choice stands where both fit.

    The setting comes with the UI, and is in the roadmap's Phase 3. Until a user sets it, the range is 65 to 140 (requirement 13), so drum and bass at 174 BPM is shown at 87.

## Acceptance criteria

The tests are in `tests/acceptance/bpm-tuning/`, except where noted. None starts `kool_spin`, so all of them run in a build loop's sandbox.

- [ ] `[auto]` **The tuning half:** Accuracy1 is at least 80% at 60–175 and 83% at 60–180, and Accuracy2 at least 95%. The test skips itself, saying so, where the audio folder is missing, as in CI. A loop is given the folder, and a skip there isn't a pass: it writes `BLOCKED.md`. (test: "BPM tuning: the tuning half", in builds without a sanitizer)
- [ ] `[auto]` **Slow tracks aren't doubled:** of the tuning half's 37 tracks annotated under 100 BPM, at least 32 are right by Accuracy1 at the default range, 65–140 (the prototype: 33). It skips itself as the test above does. (test: "BPM tuning: slow tracks", in builds without a sanitizer)
- [ ] `[auto]` **The synthetic set:** Accuracy1 at least 83%, Accuracy2 100%, and grid at least 83%; and every track right by Accuracy1 has a right grid. (test: "BPM tuning: the synthetic set", in builds without a sanitizer)
- [ ] `[auto]` **Beats follow a changing tempo:** on click tracks of 2 minutes that drift from 120 to 126 and from 110 to 130 BPM, wander by ±2% every 30 s, and step from 120 to 128, at least 95% of the beats lie within 20 ms of a click, and at least 95% of the clicks have a beat. (test: "BPM tuning: beats follow a changing tempo")
- [ ] `[auto]` **The version is raised:** `kBeatsVersion` is 2. (test: "BPM tuning: the version")
- [ ] `[auto]` **What held still holds:** every analysis-job test passes, block sizes and silence included, and the synthetic gate passes against its committed baseline on Linux and macOS. (tests: `tests/acceptance/analysis-job/`, "BPM: the synthetic set")
- [x] `[hardware]` **One analysis stays quick:** a 6-minute track in under 10 s, the existing limit, on the Linux desktop and the MacBook. (test: `tests/acceptance/analysis-job/worker_test.cpp`, "Worker: analysis time")
- [x] `[manual]` **The held-out half,** run once, after the loop: Accuracy1 at 60–180 within 6 points of the tuning half's, and Accuracy2 within 3, which is about twice the standard error of the difference between halves of this size. A larger drop means the tuning fitted its own tracks, and the last tuning changes are reconsidered.
- [ ] `[auto]` **The default range** is 65 to 140, and `ks_bpm_eval`'s is 60 to 175. (tests: `tests/acceptance/analysis-job/analyzer_test.cpp`, "Analysis: folding a grid"; "BPM tuning: the evaluation's range")
- [ ] `[manual]` **The golden values and the baselines** are recorded (requirement 15), and the nightly job passes against the new GiantSteps baseline on a `stress` dispatch.
- [ ] `[manual]` **By ear and eye:** the maintainer runs `ks-library analyze-file` on a few tracks of their own whose tempos they know, hip-hop and drum and bass among them.

## Results

**The held-out half,** run once, on 2026-12-21, after the loop, on the Linux desktop, with the analyzer at `kBeatsVersion` 2 (its code as at `db3c06f`), at 60–180:

| Score | Tuning half (316) | Held-out half (345) | Needed |
|---|---|---|---|
| Accuracy1, 60–180 | 84.49% | 91.01% | 78.49% |
| Accuracy2 | 96.52% | 97.68% | 93.52% |

It passes: the gain isn't fitted to the tuning tracks. It scores higher, not lower, at least partly because it has fewer slow tracks, which the analyzer tends to find at twice their tempo: 23 of its 345 are annotated under 100 BPM, against 37 of 316. Of the 31 tracks still wrong, 18 are at twice their tempo, 5 at half, 3 at four thirds, 1 at two thirds, and 4 others. At 60–175, from the new GiantSteps baseline, its Accuracy1 is 89.28%, against the tuning half's 81.65%. Having been looked at, this half can't serve as a held-out set for later tuning.

**Analysis time,** on 2026-12-21, for a 6-minute track, where the limit is 10 s: 1.77 s on the Linux desktop and 1.35 s on the MacBook, about the same as version 1's. Every other `[hardware]` test passed on both (`docs/hardware/`).

**By ear,** on 2026-12-21, the maintainer ran `ks-library analyze-file` on tracks of their own, at the default range, 65–140. Most were right. Two weren't:

- **A reggae track** of about 70 BPM was shown at 139.24, twice its tempo, which fits the range.
- **A soca track** was shown at 77.68 BPM, where the maintainer puts it at about 140. Twice 77.68 is 155.36. So either its tempo is about 155, and only the range halves it, or the analyzer found a wrong tempo. That isn't settled.

The maintainer has no drum and bass, so none was tried by ear; the synthetic set has some. Correcting a track's tempo by hand is in the roadmap's Phase 3.

## Out of scope

- **The setting itself,** and the page it's on (requirement 16).
- **Variable grids,** and tracks whose tempo jumps far partway through, such as 90 to 140 BPM: such a track gets one tempo, and its beats are less exact than version 1's. Variable grids would need the beats found again, with a new `kBeatsVersion`.
- **Downbeats and bars.**
- **Which beats a halved grid keeps.** `fold()` halves a tempo above the range and keeps the first beat, the earliest line of the grid as found. So of the two ways to keep every other line, it takes the one that starts first, whichever is right. A slow track found at twice its tempo can be shown with the right BPM and its lines half a beat off. (Added after the loop, 2026-12-21, by the maintainer's decision: a known limit.)
  - **How often:** the synthetic tracks `downtempo-1` and `-2`, found at twice their tempo, were each started at four points in the beat. At 65–140, 4 of the 8 were shown half a beat off; version 1, which found their true tempo, had all 8 right. The scores don't show it: GiantSteps has no beat positions, and the synthetic set's own two start where it doesn't happen.
  - **Starting on the stronger of the first two lines isn't the answer.** It put all 8 right, but it would have moved all 35 halved drum and bass cases (`two-step-1` to `-7`, 165 to 176 BPM, at five starting points each) from the kick to the snare, which was 2.6 to 2.9 times as strong.
  - **Nor is a margin.** On the tuning half, the stronger alternate lines collect 1.63 times as much onset as the weaker at the median of 30 slow tracks found doubled, and 1.21 times at the median of 110 fast tracks found right. With a margin of 1.5, 16 of the 30 would be decided, and 31 of the 110.
  - **What's left to try,** as a step of its own: the onsets of the kick's frequencies alone. It needs real tracks whose beat positions are known, and it would raise `kBeatsVersion`. Until then, the DJ moves the grid in the app (roadmap, Phase 3).
- **A tempo chosen by genre tag,** or by asking the user. Correcting a grid by hand comes with the UI.
- **Machine-learned tempo models:** they would need a dependency and an ADR.
- **Changing the evaluation's scores or sets.**

## Decisions

Made by the maintainer on 2026-12-20:

1. **The split:** a held-out half is kept, and run once, after the loop. It's the only check that the gain isn't fitted to these tracks.
2. **The golden test** checks against the fixture's truth between versions (requirement 11).
3. **The targets** stay just under what the prototype reached, so that the loop must roughly match it.
4. **Large tempo jumps** (Out of scope): losing beat accuracy there is accepted. Keeping `calculateBeatPeriod()` for the beats, with the new tempo for the grid only, would let a track's beats and grid disagree, as they do in version 1's two-thirds errors.
5. **The default range** is 65 to 140 BPM, and each user can set their own (requirements 13 and 16).
