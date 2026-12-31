# Feature: The deck views

- **Status:** Approved by the maintainer on 2026-12-30, including the six decisions at the end. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (step 5 of ADR 0005 §11)
- **Built by:** loop, except requirements 21, 29, and 30, which are built interactively, before it

## Goal

The window becomes something to mix with: a panel for each deck with an overview, transport, and tempo; the mixer's controls between them; and the keyboard. It replaces step 3's text and buttons.

## Context

- **Decisions that apply:** ADR 0005 §4 (the engine's state is the truth; the main thread never waits), §5 (the layout), and §10 (`ks::ui_model` has no Qt). ADR 0003 §4 (commands carry absolute values).
- **What exists:**
  - **Commands** for everything here: `ks::client` builds them, `Controls::send()` writes them into the ring, and the engine's state shows the result. No new message or command is needed.
  - **The cue point** is only stored by the engine: "The deck doesn't act on it" (`specs/deck/spec.md`). What the CUE button does is up to the client.
  - **`ks-ui`** has the waveform of each loaded track (`TrackWaveform`, with smaller copies that keep the peaks), and reads the engine's state once per displayed frame.
- **What we found while writing this:**
  - **Pause, then seek.** A paused deck that seeks stands exactly at the target, whether the engine takes both commands in one block or in two (read in `src/engine/deck.cpp`). In the other order, with a block between them, it plays on for that block and the fade, and ends past the cue point.
  - **The crossfader does nothing in a new session:** every channel starts as `Thru`, so a crossfader on the screen would be dead until the user assigned channels.
  - **Mixxx** (2.5, its manual and source) does the same as requirement 13 in its default cue mode, seeks on a click in the overview, has a tempo range of 8%, and starts with decks 1 and 3 on the crossfader's left and 2 and 4 on its right.
  - **The engine publishes no levels,** so the main level meter in ADR 0005 §5's drawing has nothing to show.
  - **A loop can test the window.** Its sandbox blocks Unix sockets, which every window test connected to a session uses so far. The window itself doesn't need them: step 2's window tests pass with sockets blocked, and on `offscreen`, without an X server, Qt's software renderer draws everything but the scrolling waveforms, pictures from `grabToImage()` included.
- **This spec amends:**
  - ADR 0005 §5: the panels gain tempo, nudge, trim, and the crossfader's assignment; the main meter waits (decision 5).
  - `specs/ui-process/spec.md` requirements 23 and 26, whose text and controls this replaces. Their object names stay, so its tests don't change.
  - `specs/waveforms/spec.md` requirement 12: 2 or 4 rows, not always 4. "Waveform window: follows the engine" measures a row's height by the number of rows shown.
  - `specs/processes/spec.md` requirement 9: the crossfader's sides in a new session (requirement 21). `specs/session-journal/spec.md`'s default mixer has the same sides, so that a session whose channels were all put on `THRU` is still restored, and "Journal format: the resume slot" expects them.
- **Terms:** the *hand* is a mouse button or a key held down on a control. A deck is *shown* if its row and panel are on the screen.

## Requirements

### The layout

1. **From top to bottom:** a header; the waveforms, one row for each deck shown; the panels, deck 1 on the left and 2 on the right, with 3 and 4 below them; and the library's place, which takes what's left. The mixer strip is between the left panels and the right ones.
2. **The header** has the output's state (`outputText`, as now), the main level meter (since `specs/level-meter/spec.md`), and the switch between 2 and 4 decks. The session's line, when it has something to say, is between the panels and the library's place.
3. **2 or 4 decks:** the window opens with 2. When deck 3 or 4 gets a track, or starts to play, the window shows 4 by itself, at start too. It can't be switched to 2 while deck 3 or 4 plays, so a playing deck is never out of sight. The choice isn't remembered.
4. **Sizes:** the window opens at 1280 × 800, and is at least 1152 × 720. At any size from there, with 2 or 4 decks, every control is inside the window, none overlaps another, and the library's place is at least 120 pixels high. The waveforms' rows give way first.
5. **Until step 6,** the library's place has a path field and a Load button for each of the 4 decks, shown or not. They work as in `specs/ui-process/spec.md` requirement 26.

### A deck's panel

6. **Text:** the deck's number; the file's name; the tempo as played (as in the row); the time played, the time left (`-3:12.4`), and the length, all in the track's own time; the state; and the rate. What isn't known is shown as `text.h` does already.
7. **The overview** shows the whole track across its width: the 3 bands, in the waveforms' colours, each pixel showing the highest value of what it covers. The part already played is dimmed. One line marks the position and another the cue point. Without a waveform, it has the lines only; without a known length, nothing.
8. **The overview's picture** is made once for each track, size, and screen scale, not per frame. Only the lines and the dimming move, and only when they move by a pixel. It's drawn without a shader of its own, so that it also works without a graphics driver.
9. **Seeking in the overview:** while the mouse button is held on it, the position line follows the hand. Releasing it seeks there, once, playing or paused, but no further than what has been decoded.
10. **Dragging a deck's row** in the waveforms moves the track under the playhead, with the hand, while the deck is paused: that's how a cue point is placed exactly. It seeks at most once per frame. On a playing deck, it does nothing. The wheel still zooms.
11. **The cue point** is also marked in the deck's row, and moves in the same frame as the waveform there. (A mark that's a frame behind swims against it, and "Waveform window: follows the engine" fails now and then.)

### Transport

12. **PLAY** plays or pauses, as now.
13. **CUE** does what it does on a CDJ. A deck is *at its cue point* within 1 track frame of it.
    - **Playing:** the deck pauses, and goes back to its cue point.
    - **Paused, somewhere else:** the cue point is set there.
    - **Paused, at the cue point:** the deck plays for as long as CUE is held. When it's let go, the deck pauses and goes back.
    - **PLAY while CUE is held:** the deck plays on when CUE is let go.
14. **Going back** is always `SetPlaying` 0 and then `Seek`, in that order. Letting go of CUE sends both, whatever the state says, since the state may not show the start yet.
15. **CUE is lit** while the deck is paused at its cue point, or CUE is held; PLAY while the deck plays, unless that's only because CUE is held.
16. **Tempo:** a slider of ±8% around the track's own speed. A rate beyond it, set by another client, stands at the slider's end, and the text gives the real one.
17. **Nudge,** the buttons `−` and `+`: while one is held, the deck plays 2% slower or faster than its tempo: its rate times 0.98 or 1.02. With Shift, by mouse or by key, it's 4%: times 0.96 or 1.04. Shift counts when the nudge starts; pressing it or letting it go later changes nothing. Letting go of the nudge restores the tempo, or the one the slider has been moved to meanwhile. The slider shows the tempo without the nudge, and the text the rate with it. If both are held, the last one pressed counts.
18. **What ends a hold early:** another track on the deck ends a held CUE, and letting go then sends nothing. It doesn't end a nudge, because a deck keeps its rate when a track is loaded: letting go still restores the tempo. A lost ring ends both.

### The mixer

19. **For each channel:** a fader; a trim from -12 to +12 dB; a headphone button (`PHONES`); and the crossfader's side, `A`, `THRU`, or `B`.
20. **In the strip:** the main level, the headphone level, the headphones' mix between cue and main, and the crossfader. The two levels' positions work like a fader's: the gain is the position squared, so 0 is -∞ dB and 1 is 0 dB. Trim and the two levels show their values in dB.
21. **The mixer's controls work without a track.** In a new session, decks 1 and 3 are on side `A`, and 2 and 4 on side `B` (interactive). `ks-engine` sets that when it starts without anything to resume. A restored session keeps the sides it had, and the mixer itself, without an engine process, still starts with every channel `THRU`.

### Every control

22. **A control shows the engine's state,** except while it's in the user's hand, and then until the engine has read the last command sent for it (the status block's `last_sequence` for our ring), or 500 ms have passed. Until then, what was sent counts as done. So a slider that's let go doesn't jump back for a frame, and PLAY pressed twice quickly plays and then pauses.
23. **Sliders:**
    - Pressing one changes nothing; dragging moves it by as much as the hand moves, or a tenth of that with Shift. It stops at its ends, and turns back at once when the hand does.
    - The wheel moves it by a step: 0.1% for the tempo, 0.5 dB for the trim, and 0.02 of the travel for the rest; a tenth of that with Shift.
    - A double-click puts the tempo, the trim, and the crossfader back to their centre. The others ignore it.
24. **At most one command per frame** for each slider, with the latest value. If the ring is full, it's sent with the next frame. A button that can't send says why in the session's line, as Play does now.
25. **What can't work is disabled:** the transport, the overview, and the row's dragging on an empty deck; everything that sends a command without a ring, or once the engine has gone. After a supervisor crash, all of it still works, except loading.

### The keyboard

26. **The keys,** on a deck that's shown:

    | | Deck 1 | Deck 2 | Deck 3 | Deck 4 |
    |---|---|---|---|---|
    | CUE (held) | `A` | `K` | `Z` | `,` |
    | PLAY | `S` | `L` | `X` | `.` |
    | Headphones | `D` | `J` | `C` | `M` |
    | Nudge slower, faster (held; 4% with Shift) | `Q`, `W` | `O`, `P` | `E`, `R` | `U`, `I` |

    Shift and a letter that isn't a nudge does what the letter does.

    `V` and `N` move the crossfader by 0.05 towards A and B, and `B` centres it. `+` and `-` zoom, as now.
27. **Holding and letting go:** a key's own repeats count only for the crossfader and the zoom. A key let go releases what it pressed, whatever Shift has done meanwhile: keys are told apart by where they are, since `,` with Shift is another character. On Linux that's the native scan code; on macOS, Qt has none (it's 0), and the native virtual key is the place, 0 for `A`. If the window stops being the active one, or the question about closing opens, everything held is let go.
28. **Who gets the keys:** a field, while text is written in it. A click on any control gives them back to the window, so Space never presses the button that was clicked last. Tab still reaches every control. A key with Ctrl, Alt, or Meta is never one of ours.

### The code

29. **A session for tests** (interactive): the window can be given a session that the test makes up, instead of a connection: an engine state and a command ring in the test's own memory, the files on the decks, and their waveforms. No socket or thread is involved. The test sets the state, works the window, and reads the commands from the ring. It finds the window's items by the names, and reads the properties, that `tests/acceptance/deck-views/stage_support.h` lists. `ks::client::Controls` can be made over such memory, and says which slot its ring has.
30. **2 rows** (interactive): `WaveformRenderer` draws the first 2 or all 4 rows, over the whole target.
31. **`ks::ui_model`, without Qt,** has everything with logic of its own: requirements 3, 6, 7 (the overview's columns), 9 to 18, 20, and 22 to 24, and the table of requirement 26. Every preset builds and tests it. The QML only lays things out, and passes on what the hand does.
32. **Colours** are all in `<ks/ui_model/colors.h>`, as before.
33. **No new dependency,** and no change to the protocol, the supervisor, or, but for requirement 21, the engine.

## Acceptance criteria

The tests are in `tests/acceptance/deck-views/`. A deadline in them only catches a hang. Those marked † need `kool_spin` or an X server, so they can't run in a loop's sandbox; the maintainer runs them.

Without Qt, in every preset (`sides_test.cpp`, `transport_test.cpp`, `controls_test.cpp`, `overview_test.cpp`):

- [x] `[auto]` † **A new session's sides:** 1 and 3 on `A`, 2 and 4 on `B`, and a restored session's own. (test: "Deck views: the crossfader's sides")
- [x] `[auto]` **CUE and PLAY:** the commands sent, in order, for each case of requirement 13; taps and double presses quicker than the state's delay; another track, or a lost ring, while held. (test: "Transport: cue and play")
- [x] `[auto]` **With the real engine,** rendered offline: going back ends paused at exactly the cue point, whether both commands are read in one block or in two, and from any point of a fade. (test: "Transport: back to the cue point")
- [x] `[auto]` **Tempo and nudge:** the slider's range, a rate beyond it, a nudge of 2% and of 4%, Shift pressed or let go during one, one with the slider moved meanwhile, one held while another track is loaded, two quick taps, and both held. (test: "Transport: tempo and nudge")
- [x] `[auto]` **Sliders:** relative dragging, Shift, the wheel, the double-click, the ends, and dB to position and back, -∞ and NaN included. (test: "Controls: sliders")
- [x] `[auto]` **In the hand:** a control follows it, then the engine: once the last command has been read, after 500 ms, or when another client moves it. 1,000 moves in a frame are one command, and a full ring loses none but the ones that were replaced. (test: "Controls: the hand and the engine")
- [x] `[auto]` **The keys:** every entry of the table, on shown and hidden decks; repeats; Shift let go first; and letting everything go. (test: "Controls: keys")
- [x] `[auto]` **2 or 4 decks:** requirement 3, with every order of loading, playing, and switching. (test: "Controls: decks shown")
- [x] `[auto]` **The overview:** a lone peak is in its column at any width from 1 to 4,000, for tracks of 0 points, 1 point, and 3 hours; and a column to a track frame and back. (test: "Overview: columns and positions")

The window, with a session made up by the test (`panels_test.cpp`):

- [x] `[auto]` **Every control** sends its command, to the right deck or channel, by mouse and by key, and shows what the engine's state says, wherever it came from. (test: "Panels: every control")
- [x] `[auto]` **The layout:** requirement 4, at 1152 × 720, 1280 × 800, and 2560 × 1440, with 2 and 4 decks, long names, and a session line. (test: "Panels: the layout")
- [x] `[auto]` **The overview's picture:** its colours, the dimmed part, and the lines, at chosen points. 100 frames of playing make no new picture; a new width makes one. (test: "Panels: the overview")
- [x] `[auto]` **Seeking:** in the overview, playing and paused; by dragging a row, paused; and not by dragging a playing one. (test: "Panels: seeking")
- [x] `[auto]` **The keys' owner:** a field, the window after a click on each kind of control, Space after a click, and a window that stops being active with CUE held. (test: "Panels: who gets the keys")
- [x] `[auto]` **Disabled:** requirement 25, for an empty deck, no ring, an engine that has gone, and a supervisor that has. (test: "Panels: disabled controls")

The rest:

- [x] `[auto]` † **With the real thing:** in a real session, a track is loaded, cued, played, nudged, and faded from the window, and the engine's state follows. A restarted `ks-ui` shows every control where the engine has it. (test: "Deck views: a real session")
- [x] `[auto]` † **2 rows:** the picture is right with 2 rows and with 4, and a frame draws one quad for each. (test: "Renderer: two rows")
- [x] `[auto]` † **The earlier steps' tests** all pass.
- [x] `[auto]` **Every CI configuration** passes. Run 53027895890, of pull request 107.
- [x] `[manual]` **The display's refresh rate, still:** on the Linux laptop and the MacBook, in `release`, 4 decks play for 10 minutes in a maximized window while controls are moved. `--frame-stats` shows at most 1 late frame in 1,000, and `ks-play` no late blocks. Passed on 2026-12-31 on both, through the Inpulse 500, with even scrolling and no late blocks. On the Linux laptop, at 120 Hz: 79 late frames in 93,603 over 13 minutes, or 0.84 in 1,000. On the MacBook, at 60 Hz: 1 in 34,238 over 9.5 minutes. The decks didn't all play throughout: on the laptop, the maintainer mixed between them, and on the MacBook, all 4 played together for about 4 minutes. Every row is drawn in each frame either way.
- [x] `[manual]` **A mix, on both machines:** two tracks are cued in the headphones, matched with tempo and nudge, and mixed, once with the mouse and once with the keyboard where it can. CUE feels immediate, nothing clicks, and no control jumps. Passed on 2026-12-31 on both, through the Inpulse 500: nothing clicked, even with the controls worked hard, and nudges of 2% and 4% seemed right. The maintainer suggested a larger nudge for a track that's far behind, once users can choose their own keys (roadmap, **Later**).

## Out of scope

- The library, its search and its keys, titles and artists from tags, and loading by anything but a path (step 6).
- Halving, doubling, and entering a tempo, the half-beat shift, the settings, and remembering the number of decks (step 7).
- The health view (step 9). Level meters (decision 5).
- The crossfader's curve and the bus map, which `ks-play` sets. Unloading a deck from the window.
- Hot cues, loops, beat jumps, sync, and key lock (roadmap, **Later**). Choosing one's own keys.

## Open questions

None. The maintainer settled these on 2026-12-30:

1. **A click in the overview seeks a playing deck** (requirement 9), as in Mixxx: that's how a track is skimmed in the headphones.
2. **Tempo and nudge** (requirements 16 and 17), which weren't in ADR 0005's drawing: ±8%, and 2%, or 4% with Shift. Two tracks can't be matched from the window without them, and sync is for later.
3. **All of the mixer's levels** are on the screen (requirements 19 and 20), not only the fader, the headphone button, and the crossfader that the ADR names.
4. **The crossfader's sides in a new session** (requirement 21): 1 and 3 on `A`, 2 and 4 on `B`. With the engine's constant-power curve, each deck is 3 dB quieter at the crossfader's centre than it was as `THRU`.
5. **The main level meter** needs the engine to measure and publish levels: a small, interactive step of its own, after this one and before Phase 3 closes.
6. **The keys** (requirement 26): decks 1 and 2 are on the middle row, with 3 and 4 below them, and all the nudges are on the top row. They go by letter, so they move on a keyboard that isn't QWERTY.
