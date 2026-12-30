# Feature: The waveforms

- **Status:** Approved by the maintainer on 2026-12-27, including the five decisions at the end. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (step 4 of ADR 0005 §11)
- **Built by:** interactive

## Goal

The window shows each deck's waveform and beat grid, scrolling under one playhead that marks what's audible now. Closes the roadmap's other two Phase 3 exit criteria: the display's refresh rate with 4 decks, and the latency-compensated playhead.

## Context

- **Decisions that apply:** ADR 0005 §4 (what the UI knows, and its threads), §5 (the layout), §6 (the waveform), and §10 (what has Qt, and tests). ADR 0004 §2 (an analysis is untrusted) and §8 (grids are folded when they're shown).
- **What exists:**
  - **The engine** publishes, for each deck, that track frame `position` is due at the driver at `host_time` and heard `output_latency` later. `ks::client`'s snapshot leaves both out.
  - **An analysis job** (`AnalyzeFile`) gives a file's grid, beats, and waveform: 100 points a second, 3 bands, one byte each. `ks::client` has `start_analysis()`, `next_analysis()`, and `read_analysis()`. While a deck plays, one worker takes these jobs.
  - **`ks-ui`** knows the file on each deck, and reads the engine's state once per displayed frame, on its main thread. It has no library until step 6.
- **What we found while writing this,** with throwaway prototypes on the Linux desktop (Radeon 780M, Qt 6.12.1):
  - **Drawing it is cheap.** One fragment shader, with no compute, drew 4 rows. The time from starting a frame to the GPU finishing it:

    | Size | Track | Median | 99th percentile |
    |---|---|---|---|
    | 1920 × 400 | 6 min | 0.2 ms | 1.1 ms |
    | 3840 × 800 | 6 min | 0.6 ms | 2.2 ms |
    | 3840 × 800 | 3 h | 0.6 ms | 2.3 ms |

  - **The renderer can be tested without a screen.** Qt's `offscreen` platform draws a `QQuickRhiItem` if it has an X server, and `QT_QUICK_BACKEND=rhi` is set. A private `Xvfb` with Mesa's software driver is enough, and was clean under AddressSanitizer. Without an X server, no Qt platform we have gave a usable context.
  - **`<rhi/qrhi.h>` is in Qt's private headers.** The CMake target for them, `Qt6::GuiPrivate`, needs Ubuntu's `libxkbcommon-dev`.
  - **Qt doesn't say when a frame reaches the screen.** Its public headers have only the display's refresh rate.
  - **Block times are uneven with miniaudio,** and so on macOS: `host_time` is when the audio thread woke. PipeWire's latency cancels that out. miniaudio's latency is also an estimate, from the buffer's size.
- **This spec amends:** ADR 0005 §6, whose waveforms come from the track's cache file: here they come from an analysis job, until the library is in the UI (requirement 6). ADR 0005 §10, for `Xvfb` and the new packages. `specs/ui-process/spec.md`, whose "Out of scope" leaves the second session to step 6.
- **Terms:** a deck's *row* is its strip of the waveform area. Its *drawn position* is the track frame at the playhead. The *span* is how many seconds the area's width shows.

## Requirements

### Where the playhead is

1. **The snapshot:** `ks::client`'s `DeckInfo` gains `host_time` and `output_latency`. A latency that is negative or above 1 s reads as 0.
2. **What's audible:** for a frame that will be on the screen at time `t`, a playing deck's position is `position + rate × track_sample_rate × (t − host_time − output_latency)`. That's limited:
   - to 250 ms of playing from the published position, so a dead engine's waveform stops;
   - to between the track's start and what has been decoded.

   A deck that's paused, or waiting for the decoder, is at its published position. A position or a rate that isn't finite, or a rate or a sample rate that a deck can't have, draws an empty row.
3. **Smoothing:** the drawn position runs at the deck's rate, and closes its distance to requirement 2's position with a time constant of 150 ms. If that distance is more than 30 ms of the track, as after a seek, it jumps there. At requirement 2's limits, it stops without shaking. A paused deck is drawn exactly where it is, and one that starts to play stays there until its sound is heard.
4. **The time `t`:** the time at which the frame is drawn, plus the display's delay. Successive frames are a whole number of refresh intervals apart, with the same slow correction as in requirement 3, so that a frame drawn 2 ms late doesn't move the picture by 2 ms. If the refresh rate isn't known, `t` isn't corrected.
5. **The display's delay** is 2 refresh intervals on Linux and 6 on macOS, set by the filmed measurement (see the criteria). `ks-ui --display-delay <ms>` (0 to 200) overrides it, for measuring.

### Where the waveform comes from

6. **An analysis job for each loaded track:** when `DeckFiles` names a track that `ks-ui` has no analysis of, it opens the file, read-only, and has it analyzed at once. Nothing is stored. From step 6 on, a track in the library comes from the cache instead, and this remains for the others.
7. **A session of its own** carries these jobs, on a thread of its own, so that they never delay a load, and the main thread never waits (ADR 0005 §3 and §4). It connects and reconnects as the first does, and never attaches as the UI.
8. **Answers:**
   - **refused,** or a segment that `read_analysis()` refuses: the row says `No waveform: <why>`, and the track isn't asked for again;
   - **unavailable,** or a lost connection: it's asked for again after 1 s, and then every 5 s, while it's on a deck;
   - **for a track that has left its deck:** dropped.
9. **Kept while loaded:** the same file on two decks is analyzed once. An analysis is dropped when no deck has its file.
10. **The right track:** an analysis is only drawn if its sample rate is the one the engine reports, and, once decoding has ended, its length is too. Otherwise, the row says `No waveform: the file has changed since it was loaded`.
11. **While there's no waveform,** the row says `Analyzing…`, and still shows its position by a line at the track's start and one at its end.

### The picture

12. **The area** is at the top of the window, across its full width, with 4 rows of equal height, deck 1 at the top. One playhead line, in the centre, crosses all of them. Step 3's text and controls stay below it, until step 5. (From step 5 on, the area is under the window's header, and has 2 rows or 4: `specs/deck-views/spec.md` requirements 1 to 3.)
13. **Each row** shows, on its left, the deck's number and its tempo as played: the grid's BPM, folded into `kDefaultBpmRange`, times the rate, with one decimal.
14. **Time is the scale:** a row shows `span × rate` seconds of its track, so that two decks in time have their grid lines at the same places. The music moves from right to left, and in reverse from left to right. A rate between -0.1 and 0.1 is drawn at the scale of 0.1.
15. **The bands** are drawn from the row's middle, mirrored, over each other: low in blue, then mid in orange, then high in white. The height is the square root of the point's value, with the mid band at 80% and the high at 55% of the row's. Every colour the window uses, the text's included, is a named constant in one header (`<ks/ui_model/colors.h>`), from which the shader and the QML take theirs: changing one is a change to one line.
16. **No point is lost:** a pixel shows the highest value of every point it covers, and values between two points are interpolated, so that a peak neither flickers nor disappears as it moves, at any zoom.
17. **Grid lines:** one per beat of the folded grid, from its first beat to the track's end, in every row that has a grid. They're left out if they would be less than 8 pixels apart.
18. **Zoom:** the span is 2, 4, 8, 16, 32, or 64 s, and starts at 8. `+` and `-`, and the mouse wheel over the waveforms, change it for all rows. It isn't remembered.
19. **One `QQuickRhiItem`** draws every row in one pass, from positions computed together. It isn't redrawn while nothing in it has changed.
20. **The work per frame depends on the pixels,** not on the tracks. A track is uploaded once, in one texture, with copies at half the resolution, and half again, each keeping the peaks. A frame changes only the rows' uniform buffers. No compute shader is used.
21. **Losing the graphics device,** or hiding and showing the window, uploads everything again.
22. **Without a graphics driver,** Qt draws the window in software, which can't draw the item. The area then says `No graphics driver: the waveforms can't be drawn`, a log line says so too, and everything else works. (`ks-ui: opens its window`, an earlier step's test, allows for that line.)

### The code

23. **`ks::ui_model`, without Qt,** has requirements 2 to 4, 10, 13, 14, 17, and 18, and the smaller copies of requirement 20. Every preset builds and tests it.
24. **The renderer proper** is a class that takes a `QRhi`, a render target, and the rows. The `QQuickRhiItem` only wraps it, so a test can draw into an image without a window.
25. **`cmake/KsQt.cmake`** also finds Qt's shader tools and `Qt6::GuiPrivate`. If `libxkbcommon-dev` is missing, it says how to install it. Only `ks::ui` and its tests link to them. The shaders are compiled at build time, for OpenGL 3.3 and OpenGL ES 3.0, Vulkan, and Metal.
26. **Measuring:** `ks-ui --frame-stats` logs a line every 10 s: the frames drawn, the display's refresh rate, how many frames were late (more than 1.5 refresh intervals after the one before), and the longest interval.
27. **Tests that draw** on Linux start an `Xvfb` of their own, with its own display number and no TCP, and Mesa's software driver. They skip themselves if `Xvfb` isn't installed, unless `KS_REQUIRE_XVFB=1`, which CI sets. On macOS, the renderer's tests draw with Metal, without a window.

## Acceptance criteria

The tests are in `tests/acceptance/waveforms/`. A deadline in them only catches a hang.

Without Qt, in every preset (`geometry_test.cpp`, `playhead_test.cpp`):

- [x] `[auto]` **The snapshot** has each deck's host time and latency, and an impossible latency reads as 0. (test: "Waveforms: a deck's timing")
- [x] `[auto]` **What's audible:** requirement 2's position, forward, in reverse, at rates other than 1, and with latencies from 0 to 200 ms. It stops 250 ms after the engine does, and at both ends of what's decoded. Paused and waiting decks stay put. NaN, infinities, and rates a deck can't have draw an empty row. (test: "Playhead: what is audible")
- [x] `[auto]` **Smoothness:** with block times that are off by up to 2 ms, and frames drawn up to 4 ms late, at 60 and 120 Hz, no step between two frames differs from an even one by more than 0.5 ms of playing, and the drawn position stays within 4 ms of the true one. Nothing moves backwards when a deck starts. A seek is drawn at the next frame. (test: "Playhead: smooth and right")
- [x] `[auto]` **Decks in time stay in time:** two decks of different tempos, matched by rate, have their grid lines within 0.1 pixels of each other in every frame. (test: "Playhead: decks in time")
- [x] `[auto]` **Geometry:** the visible points, the copy used, the grid lines, and the tempo shown, for each span, including a track 3 hours long, where a line is within 0.1 pixels of its beat at the end. (test: "Waveforms: rows and grid lines")
- [x] `[auto]` **The copies** keep every peak, for tracks of 0, 1, 2, and an odd number of points, and the most a track can have. (test: "Waveforms: smaller copies keep the peaks")

The renderer, drawn into an image (`renderer_test.cpp`):

- [x] `[auto]` **The picture:** at chosen points, each band's colour and height, the background, the grid lines, the playhead, and an empty row. (test: "Renderer: bands and lines")
- [x] `[auto]` **Peaks:** one loud point in a silent track is visible at every span, at any fraction of a pixel. (test: "Renderer: a lone peak is always visible")
- [x] `[auto]` **Work, not time:** 100 frames of moving waveforms upload no texture, draw 4 quads each, and write the same number of bytes for a track of 1 minute as for one of 3 hours. (test: "Renderer: work per frame")
- [x] `[auto]` **A new graphics device** gives the same picture. (test: "Renderer: a lost device")

The window (`window_waveform_test.cpp`):

- [x] `[auto]` **From the file to the screen:** in a real session, on `Xvfb`, another client loads and plays a track that beeps once a second. Its row goes from `Analyzing…` to a waveform that moves, and that shows a beep where the engine's position says one is. A seek and an unload follow. (test: "Waveform window: follows the engine")
- [x] `[auto]` **Analysis answers,** with the test playing `kool_spin`: refused, unavailable and then found, an invalid segment, a track that leaves its deck first, the same file on two decks, a lost connection, and an answer of another length. (test: "Waveform window: analysis answers")
- [x] `[auto]` **It never delays a load:** with an analysis that doesn't end, a track is loaded and played from the window, and pings are answered. (test: "Waveform window: a slow analysis")
- [x] `[auto]` **Without a graphics driver,** on `offscreen` without an X server, the window says so, and its controls work. (test: "Waveform window: no graphics driver")

Speed, on the reference machines (`renderer_test.cpp`):

- [x] `[hardware]` **Drawing** 4 rows at 3840 × 800, until the GPU has finished: 99th percentile under 4 ms on the Linux desktop and the MacBook. (test: "Renderer: time per frame")

Everything else:

- [x] `[auto]` **The earlier steps' tests** all pass.
- [x] `[auto]` **Every CI configuration** passes, with `Xvfb` on Linux and Metal on macOS.
- [x] `[manual]` **The display's refresh rate (the roadmap's exit criterion):** in `release`, on the Linux laptop with the Inpulse 500 and on the MacBook, 4 decks play for 10 minutes in a maximized window. `--frame-stats` shows at most 1 late frame in 1,000, `ks-play` shows no late blocks, and the scrolling looks even. Passed on 2026-12-29 on the Linux laptop, at 120 Hz: 0.66 late frames in 1,000 over 11 minutes, no late blocks, and even scrolling. Passed on 2026-12-29 on the MacBook, at 60 Hz, with the Inpulse 500: no late frame in about 33,000 over 9 minutes, no late blocks, and even scrolling. The tracks were of different lengths, so all 4 decks played for about 6 of those minutes, and fewer for the rest; every row is drawn in each frame either way.
- [x] `[manual]` **The playhead is audible time (the roadmap's exit criterion):** on both machines, a click track with a click on each beat plays at a span of 2 s, and a phone films the screen and the speaker in slow motion. Over 10 clicks, the average time between a grid line crossing the playhead and its click is within 20 ms, once the platform's default delay is set. The measurements are noted here. If macOS misses it because of Core Audio's latency, see decision 5. Passed on 2026-12-29 on the Linux laptop, at 120 Hz, with the default delay: over 45 clicks, the lines crossed about 1 ms after the clicks (between 3 ms before and 5 ms after, given how closely the phone's own offset is known), at the Inpulse 500's output. The clicks were filmed through speakers that a receiver plays 21 ms after that output, measured against the headphones and taken out; kool_spin can't know of such a delay, and with it the lines crossed about 19 ms before the clicks. On the MacBook, on 2026-12-29, at 60 Hz with its own speakers, the first default, 2 refresh intervals, missed: the lines crossed about 65 ms after the clicks. With `--display-delay 100`, over 39 clicks, they crossed about 2 ms before (between 7 ms before and 2 ms after), so macOS's default became 6 refresh intervals. Core Audio's own figures replaced miniaudio's estimate of the sound's latency at the same time (`specs/miniaudio-devices/spec.md` requirement 7): 30 ms, where the speakers' come to about 24 ms and the Inpulse 500's to about 12 ms. Passed on 2026-12-29 on the MacBook with both defaults, through headphones on the Inpulse 500: over 41 clicks, the lines crossed about 12 ms before the clicks (between 19 and 8 ms before, given how closely the phone's own offset is known).
- [x] `[manual]` **By eye, on both machines:** two tracks matched by ear have lines that stay together, and nothing jumps when a deck starts, stops, or changes its rate. Passed on 2026-12-29 on the Linux laptop. On the MacBook, the lines stay together, but the picture jumps back when a deck pauses, by about 50 to 60 ms of track as filmed with `--display-delay 100`: the frames already on their way to the screen show what would have been heard next. The paused picture is the right one. For the same reason, it skips slightly when a deck starts. The maintainer accepted both on 2026-12-29 as a known limit, to be improved in a later phase. A change of rate only rescales the row, as requirement 14 asks, and the playhead stays on the sound.

## Out of scope

- The library's cache, and storing an analysis (step 6).
- The deck panels, the overview, seeking by dragging, the 2-or-4-decks switch, mixer controls, and the rest of the keyboard (step 5).
- The user's BPM range, tempo corrections, and the half-beat shift (step 7). Until then, a tempo halved to fit the range can have its lines on the off-beats.
- Downbeats and bars: the analysis doesn't find them.
- Analyses of loaded tracks passing those that another client, such as `ks-library analyze`, asked for first.

## Open questions

None. The maintainer settled these on 2026-12-27:

1. **Analysis jobs only, until step 6** (requirement 6): each load, and each restart of the UI, analyzes the track again, about 2 s for 6 minutes. Reading the library's cache now would have brought SQLite into `ks-ui` two steps early, with a reader that step 6 replaces by a writer.
2. **Zoom is in this step** (requirement 18): the renderer's smaller copies are only used when zoomed out, and the filmed check needs 2 s.
3. **Two more Ubuntu packages:** `libxkbcommon-dev`, to build the UI, and `xvfb`, for the tests that draw, which skip themselves without it.
4. **The colours** of requirement 15: blue, orange, and white, as constants that are easy to change.
5. **If the MacBook misses 20 ms** because miniaudio estimates the latency: the result is recorded, the roadmap's box stays open for macOS, and a native Core Audio backend becomes a step of its own, as ADR 0005 §6 foresees.
