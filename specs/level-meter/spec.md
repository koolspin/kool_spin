# Feature: The main level meter

- **Status:** Approved by the maintainer on 2026-12-31, including the five decisions at the end. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (the main meter in ADR 0005 §5's drawing; a step of its own between steps 5 and 6)
- **Built by:** interactive

## Goal

The window shows how loud the main output is, and when the limiter is turning it down. The engine measures both, since only it has the sound.

## Context

- **Decisions that apply:** ADR 0002 §5 (the safety stage), ADR 0003 §3 (output doesn't depend on the block size) and §5 (state out), and ADR 0005 §4 (the engine's state is the truth) and §5 (the layout).
- **What exists:**
  - **The safety stage** turns NaN and infinite samples to 0, applies the fade, limits each stereo pair separately, and clamps to −1 dBFS. It already works out each pair's peak in each frame, just before the limiter.
  - **`limited_frames`,** in the status block, counts the frames in which any pair was limited. It can't tell the main output from the headphones.
  - **`RenderStats`** carries what the render core counted to the engine, which publishes it after each block.
- **What decides the design:**
  - **A block is shorter than a displayed frame.** 128 frames at 44.1 kHz last 2.9 ms, and a frame at 60 Hz lasts 16.7 ms. A client that read each block's own peak would miss most of them. So the engine publishes a level that rises at once and falls slowly: whoever reads it, however seldom, still sees a peak that has passed. It also works for several clients at once, which "the peak since the last read" wouldn't.
  - **After the limiter, there's nothing to see:** the output never exceeds −1 dBFS, however far over the mix is. Before it, the meter says how much to turn down.
  - **The limiter will often work.** The main level starts at 0 dB, and many masters peak near 0 dBFS, so one such track with its fader up is already over the ceiling. Two of them at the crossfader's centre can be about 3 dB further. The light in requirement 11 will then be on for much of a set, until the main level is turned down. That's true, and it's what the meter is for, but it will be noticed.
- **This spec amends:**
  - `specs/state-out/spec.md` requirements 7 and 15, and ADR 0003 §5: a new block, layout version 4, and two new values in `RenderStats`.
  - `specs/ks-play/spec.md` requirement 25: `status` prints one more line.
  - `specs/deck-views/spec.md` requirement 2: the header also has the meter.
- **Earlier tests that change,** which approving this spec approves:
  - The layout version is 4, not 3, in "State: the layout", "Resume state: the layout", and "Health: the block's layout". In the last one, the health block no longer ends the layout.
  - "ks-play: status" expects one more line.
  - "Render core: the graph hears about each rendered block" compares all of `RenderStats` with the core's accessors. The meters have none, so it takes them from the stats. (Found while writing the tests; approved with them.)
  - `stage_support.h`'s made-up engine publishes the new block too, and names the meter's items.

## Requirements

### What's measured (`SafetyStage`)

1. **Where:** in the safety stage, for each channel, after NaN and infinite samples have become 0 and the fade has been applied, and before the limiter. What's measured includes the main level and every other gain.
2. **A channel's level** is a peak with a slow fall. In each frame, it becomes the larger of the sample's absolute value and the level before it times *d*. *d* makes it fall by 20 dB in 1.7 s at the block's sample rate, as in a peak meter of IEC 60268-10 type I. A level that falls below 10⁻⁶ (−120 dB) becomes 0.
3. **It's worked out per frame,** in double, and carried across blocks. The level after a frame is the same, bit for bit, whatever the block size.
4. **A channel that the block doesn't have** has a level of 0. A new sample rate changes *d*, not the levels.
5. **Limited frames, for each pair:** the frames in which that pair's limiter gain was below 1, since the engine started. `limited_frames` stays as it is.
6. **The output doesn't change,** not by one bit.

### What's published (`<ks/ipc/state.h>`)

7. **`MeterState`,** in this order:

   | Field | Meaning |
   |---|---|
   | `heartbeat` | The status heartbeat of the block that published it. |
   | `main_left` | Real: the level of the main bus's first device channel, as a gain: 1 is 0 dBFS. It may be above 1. |
   | `main_right` | Real: the same for its second channel. |
   | `main_limited_frames` | The limited frames of the main bus's pair. |

   The main bus's channels are those of the bus map that the block was rendered with.
8. **`EngineState`** gains `meters`, a `Seqlock<MeterState>`, after `health`. Nothing before it moves. `kEngineStateLayoutVersion` becomes 4. The engine writes the block from the audio thread, after every block it renders, with the others.
9. **`ks::client`:** `Snapshot` gains `meters`, with the two levels and the count. As with every other real, the levels are passed on as they are, even NaN.
10. **`ks-play status`** prints one more line, after `mixer`: `meter main_left_db=-3.2 main_right_db=-3.41 main_limited_frames=0`. A level of 0 is `-inf`.

### What the window shows

11. **In the header, in the middle of the window:** `MAIN`, two horizontal bars, left above right, and the light `LIMIT`. It's the same with 2 decks and with 4.
12. **The scale** is in dB, so it's logarithmic in amplitude, as a mixer's meter is: from −36 to +6 dBFS, with every dB 8 pixels wide. A level below it, and NaN, show an empty bar; one above it, infinity included, a full one.
13. **The colours:** a bar is green up to −6 dBFS, amber from there to the ceiling of −1 dBFS, and red above it, each part keeping its colour as the bar grows. A line across both bars marks the ceiling. The ceiling is one constant, `ipc::kOutputCeilingDb`, which `SafetyConfig`'s default uses too.
14. **`LIMIT`** is lit while the limiter turns the main output down, and for 1 s after: that is, for 1 s from each read in which `main_limited_frames` has grown. A count that's lower than before (a new engine), and the first one read, light nothing.
15. **No smoothing in the window:** the bars show the level as published, once per displayed frame, to the nearest pixel.
16. **Without an engine:** the bars are empty and the light is off before the engine's first block, and once it has gone (its heartbeat has stood still for as long as `SessionLine` says). After a supervisor crash, the meter works on. It doesn't need a command ring.
17. **`ks::ui_model`, without Qt,** has the scale, the light, and requirement 16. The colours are in `<ks/ui_model/colors.h>`. The meter is drawn with plain rectangles, without a shader.
18. **No new dependency,** and no change to the protocol, the supervisor, or the commands.

## Acceptance criteria

The tests are in `tests/acceptance/level-meter/`. A deadline in them only catches a hang.

The engine, rendered offline, in every preset (`meter_test.cpp`):

- [x] `[auto]` **The level:** for a sine at −20 dBFS on the left and at −12 on the right, each is within 0.1 dB; one at +4 dBFS reads +4, while the output stays at the ceiling. The main level, a mute's fade, and a NaN count as in requirement 1. (test: "Meter: what's measured")
- [x] `[auto]` **The fall:** a single full-scale frame, then silence: 20 dB less after 1.7 s, at 44.1 and at 96 kHz, and exactly 0 in the end. (test: "Meter: the fall")
- [x] `[auto]` **Any block size:** the same levels and counts after the same frame, bit for bit, with blocks of 1, 37, 128, and 512 frames. (test: "Meter: any block size")
- [x] `[auto]` **The main output only:** loud headphones move neither its levels nor its count; with the buses swapped, the meter follows the main bus from the block that uses the new map; a device with 1 channel gives 0. (test: "Meter: the main output only")
- [x] `[auto]` **The same sound:** a mix that's limited comes out bit for bit as a plain copy of the stage without the meter makes it. (test: "Meter: the output doesn't change")
- [x] `[auto]` **The block:** `MeterState`'s size and offsets, its place, and version 4. What the engine publishes reaches `ks::client`'s snapshot, NaN and infinity included. (tests: "Meter: the block's layout", "Meter: the client's copy")
- [x] `[auto]` **Real-time rules:** the above renders under the `rtsan` preset, with nothing reported.

Without Qt, in every preset (`meter_model_test.cpp`):

- [x] `[auto]` **The scale:** both ends, each colour's limits, 0, negative numbers, NaN, and infinity. (test: "Meter: the scale")
- [x] `[auto]` **The light and the engine:** requirement 14, with a made-up clock, a restarted engine, and a first read of a large count; and requirement 16. (test: "Meter: the light")

The window, with a session made up by the test (`meter_window_test.cpp`):

- [x] `[auto]` **The picture:** the colours at chosen points of the bars for quiet, loud, and too loud; the light; an engine that has gone; and no ring. At 1152 × 720 and 2560 × 1440, with 2 and 4 decks, the meter is inside the header, and overlaps nothing. (test: "Meter: the window")

The rest:

- [x] `[auto]` **With the real thing:** in a real session, a track with a known peak plays, and `ks-play status` shows its level within 0.1 dB. (test: "Meter: a real session")
- [x] `[auto]` **The earlier steps' tests** all pass, but for the changes listed above.
- [ ] `[auto]` **Every CI configuration** passes.
- [x] `[manual]` **The display's refresh rate, still:** on the Linux laptop, in `release`, 4 decks play for 10 minutes in a maximized window, through the Inpulse 500. `--frame-stats` shows at most 1 late frame in 1,000, and `ks-play` no late blocks. Step 5 left little room here, at 0.84. Passed on 2027-01-01, at 120 Hz: 48 late frames in 82,856 over 11.5 minutes, or 0.58 in 1,000, at most 2 in any 10 s, and no late blocks. An earlier run that day had 1.30, while the maintainer kept switching to other windows, so it was repeated with ours in front throughout.
- [x] `[manual]` **By eye and ear,** on the Linux laptop and the MacBook: the bars move with the music; turning the main level down moves them by as much; two loud tracks light `LIMIT`, and turning down puts it out. Confirmed by the maintainer on both on 2027-01-01.

## Out of scope

- Meters for the channels and the headphones. A meter for each channel, after its trim, is how a DJ matches two tracks' loudness, so it's worth a step later; it isn't in ADR 0005's drawing.
- RMS or loudness (LUFS), true peaks between the samples, and a mark that holds the highest peak.
- Delaying the meter by the output latency, as the waveforms are.
- Changing the main level's default, or setting trims from the loudness that the analysis measures.

## Open questions

None. The maintainer settled these on 2026-12-31:

1. **Peak, before the limiter** (requirements 1 and 2), not after it, and not RMS. RMS would say more about loudness, but nothing about headroom, which is what the main output's meter is for.
2. **Stereo** (requirement 11), though ADR 0005's drawing has one bar.
3. **In the header** (requirement 11), as drawn, not in the mixer strip. With 2 decks, the strip has about 20 pixels of height to spare.
4. **A `meter` line in `ks-play status`** (requirement 10), so that a real session can be checked without the window.
5. **No meters for the channels yet** (**Out of scope**). They change the layout version once more when they come.
