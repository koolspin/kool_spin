# Tuning the BPM analyzer (Phase 2, step 7b)

## Summary

The analyzer now chooses one tempo from the whole track, and fits one grid to the whole track's onsets. Before, it chose tempos from windows of about 6 s, which often found two thirds of the true tempo, and fitted the grid to the longest run of detected beats, which a section without drums threw off. `kBeatsVersion` is 2, so `ks-library analyze` analyzes every track again.

| Set | Score | Version 1 | Version 2 | Target |
|---|---|---|---|---|
| GiantSteps, tuning half | Accuracy1, 60–175 | 37.66% | 81.65% | 80% |
| GiantSteps, tuning half | Accuracy1, 60–180 | 37.97% | 84.49% | 83% |
| GiantSteps, tuning half | Accuracy2 | 56.96% | 96.52% | 95% |
| Synthetic | Accuracy1, 60–175 | 64.58% | 85.42% | 83% |
| Synthetic | Accuracy2 | 100.00% | 100.00% | 100% |
| Synthetic | Grid, 60–175 | 41.67% | 85.42% | 83% |

The three tuning leads were tried, none earned its place, and the method keeps the spec's constants. The held-out half, run once after the loop, scores higher than the tuning half: Accuracy1 91.01% at 60–180, and Accuracy2 97.68%. So the gain isn't fitted to the tracks that the method was developed on.

The default BPM range is also now 65 to 140, the maintainer's choice, made before the loop.

## What was built, task by task

1. **The onset function and the tempo** (`src/analysis/tempo.{h,cpp}`, private): `onsets()` subtracts the local mean over 0.4 s from qm-dsp's detection function. `autocorrelation()` covers the whole track. `choose_tempo()` scores 60 to 200 BPM by how well the track repeats at a beat, half a bar, a bar, and two bars, less a penalty that rejects two thirds and four thirds of the true tempo, times a log-normal weight centred on 130 BPM. Tests: `tests/analysis/tempo_test.cpp`.
2. **The grid fitted to the onsets** (`src/analysis/grid_fit.{h,cpp}`, private): `fit_grid()` takes the period, within 1.5% of the chosen one, and the phase whose lines collect the most onset, each line weighted by a Gaussian. Tests: `tests/analysis/grid_fit_test.cpp`. The new fuzz target `ks_tempo_fuzz` calls the tempo and the grid fit directly, and its checks also run in every preset ("Tempo: the fuzz target's checks").
3. **The analyzer uses them** (`src/analysis/analyzer.cpp`): the grid is found first, and `calculateBeats()` is given its period for the whole track. `calculateBeatPeriod()` is no longer called, and the old grid fit is gone. Tests: `tests/analysis/analyzer_test.cpp`.
4. **Tuning, tracks at twice their tempo:** tried and reverted. No feature separated the 29 doubled tracks from the right ones. Halving by rule, at two settings, lowered Accuracy1 at 60–180 to 83.54% and 84.18%.
5. **Tuning, frequency bands:** tried and reverted. The best of four settings gained 0.64 points of Accuracy1 at 60–180, under the 1.00 needed, and lost 0.32 of Accuracy2.
6. **Tuning, tracks at four thirds of their tempo:** tried and reverted. The best of three settings gained 0.32 points, and lost 0.32 of Accuracy2.

`plan.md` has every setting's scores. What's still wrong on the tuning half at 60–180 is 49 tracks: 29 at twice their tempo, 6 at half, 6 at four thirds, 3 just above the range and folded, 1 at two thirds, and 4 others.

## Results

- **In the loop's sandbox (the finishing pass), Linux:** the complete `debug`, `asan`, and `rtsan` suites (1,096, 1,091, and 1,093 tests) each fail the same 169 tests, by name, and nothing else. The sandbox blocks the Unix sockets that those tests need. All 19 BPM tests pass in `debug`, and "the tuning half" and "slow tracks" ran on the audio rather than skipping. `asan` reports nothing, and `rtsan` only the two reports that its canary guardrail provokes on purpose. `tools/lint.sh` is clean.
- **Outside the sandbox, by the maintainer** (2026-12-21, at `db3c06f`, on the Linux desktop): all three suites pass with no failures, the 169 included. Nothing in `src/`, `tests/`, or the build files has changed since.
- **Fuzzing:** `ks_tempo_fuzz` (3,000 inputs) and `ks_analyzer_fuzz` last ran, clean, in pass 3. The source hasn't changed since.
- **Not run by the loop:** `tsan`, the full `release` suite, anything on macOS, and the `[hardware]` tests. Since then, outside the sandbox, `tsan` and `release` have passed at `af9dc0c`, and the `[hardware]` tests on both machines.

## Deviations and choices

None of these departs from the spec. The first five are recorded in the plan's decisions, the last in its notes:

- **The local mean's window is centred,** and cut short at the track's ends.
- **The autocorrelation isn't corrected** for the shorter overlap at long lags.
- **`calculateBeats()` gets the raw detection function,** not the onsets, and the grid's period as a fraction of a step.
- **No tempo means no beats and no grid,** rather than beats at a made-up tempo.
- **The minimum of 641 detection-function values stays** (about 7.4 s of audio), although only the removed `calculateBeatPeriod()` needed it.
- **`ks_tempo_fuzz` makes at most 2,048 values,** where the plan said "a few thousand", so that 3,000 inputs take about a minute.

## Things to know at review

- **Slow tracks are still doubled in a wide range.** At 65–140 the range prevents it ("BPM tuning: slow tracks" passes). At 60–180 most of what's wrong is a slow track at twice its tempo. The tuning tasks found no fix, so it rests on the user's range (requirement 16).
- **A halved grid can be half a beat off.** When a tempo is halved to fit the range, the grid keeps its earliest line, which may be an off-beat: 4 of 8 synthetic slow tracks found doubled were shown that way at 65–140, and version 1 had all 8 right. The BPM scores don't show it. The simple fix, starting on the stronger line, moves halved drum and bass onto the snare, so it's a known limit for now. The spec's "Out of scope" has the measurements, and the roadmap has the control that corrects it. Nothing plays from the grid yet.
- **The baselines and golden values are version 2's,** recorded after the loop on the Linux desktop. All 661 GiantSteps tracks at 60–175: Accuracy1 85.63% (version 1: 36.76%), and Accuracy2 97.13% (54.01%). The golden beats are the same as version 1's; its grid moved from 125.9911 to 125.9885 BPM, and its first beat by 28 frames.
- **A tempo that jumps far partway through a track** gets less exact beats than in version 1, as the spec accepts.

## Still to do by the maintainer (requirement 15)

- [x] `[manual]` **The held-out half, run once** (2026-12-21): Accuracy1 91.01% at 60–180, where 78.49% was needed, and Accuracy2 97.68%, where 93.52% was. Recorded in the spec's "Results".
- [x] **The golden values and both baselines** recorded at version 2.
- [x] `[manual]` **The nightly GiantSteps job** passing against its new baseline, on a `stress` dispatch (2026-12-21, run 50867424326, at `cb7bf24`): Accuracy1 85.63% and Accuracy2 97.13%, the baseline's own. Every test also passed ten times over, on Linux `tsan` and macOS `release`.
- [x] `[hardware]` **"Worker: analysis time"** (2026-12-21), where the limit is 10 s: 1.77 s on the Linux desktop, and 1.35 s on the MacBook. Every other `[hardware]` test passed on both.
- [x] `[manual]` **By ear and eye** (2026-12-21), on tracks of the maintainer's own. Most were right, every hip-hop track among them; a reggae track was shown at twice its tempo, and a soca track above 150 BPM at half, as the default range has it (the spec's "Results"). The maintainer has no drum and bass to try, and accepted the check without it.
- [x] **`CLAUDE.md` and the roadmap** updated for this step.
- [ ] **macOS:** the synthetic gate has to pass there too (`[auto]` "What held still holds"). It passed in the `stress` run's macOS `release` job; CI on the pull request checks it in `debug` and `release`.

## Learnings worth adding to `CLAUDE.md`

- **`ks_analyzer_fuzz` can't reach the tempo and grid code:** its inputs are too short to have beats. A change to either is fuzzed by `ks_tempo_fuzz`.
- **Tuning is measured in `release`** with `ks_bpm_eval --part tuning`, which takes about 28 s. The same scores in `debug` take over 2 minutes.
- **For build loops** (`docs/process.md` may suit these better):
  - The finishing pass can't pass the complete suite in the sandbox. This loop had to stop with `BLOCKED.md` and wait for the maintainer to run it outside. A rule in the build prompt for the socket tests would avoid that.
  - Running the `debug` acceptance tests in parallel, except the BPM ones, cuts them from about 35 minutes to 3. The BPM tests already use every core, so they run by themselves.

## Protected paths

The loop's commits (`c713d13` to `db3c06f`) touch no protected file. These need the `protected-paths-approved` label, and were made interactively:

- `30d88f0`: the spec, and the roadmap's settings page.
- `a94b841`: the default range in ADR 0004 and two earlier specs, `ks_bpm_eval --part` and its own range, and "Analysis: golden results" between versions.
- `5450154`: this feature's acceptance tests.
- `ff45950`: the spec's additions after planning, and the analysis tests that follow the versions.
- The commit after the handoff, "a halved grid can be half a beat off": the spec's "Out of scope", and the roadmap.
- The commit that records the held-out half: the spec's "Results".
- The commit that records version 2's values: "Analysis: golden results", both baselines, and the spec's "Results".
- The two hardware tier commits: `docs/hardware/`.
- The commits that close out the documents: `CLAUDE.md`, the roadmap, and the spec's criteria and "Results".

🤖 Generated with [Claude Code](https://claude.com/claude-code)
