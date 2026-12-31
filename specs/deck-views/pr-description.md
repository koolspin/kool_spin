# The deck views (Phase 3, step 5)

The window is now something to mix with: 2 or 4 decks, each with a panel under its scrolling waveform, the mixer between the panels, and the keyboard. It replaces step 3's text and buttons. The spec is `specs/deck-views/spec.md`.

## What was built

**Interactively, before the loop:**

- **A new session's crossfader sides** (requirement 21): decks 1 and 3 on `A`, 2 and 4 on `B`. A restored session keeps its own.
- **A made-up session for the window's tests** (requirement 29), without a socket or a thread, so that a build loop can test the window.
- **`WaveformRenderer` with 2 rows or 4** (requirement 30).

**By the loop,** 16 tasks:

1. **`ks::ui_model`, without Qt** (tasks 1 to 6): the sliders, the keys, how many decks are shown, the overview's columns and positions, tempo and nudges, CUE and PLAY, and seeking. What was sent counts as done until the engine has read it, or for 500 ms.
2. **The window's parts** (7 to 9): `Deck` and `Sender`, the layout, and `DeckButton`, which acts when it goes down.
3. **The controls** (10 and 11): `SliderValue` and `HandSlider`, the tempo, and the mixer (`Mixer`, `Channel`, and `MixerStrip`).
4. **The keyboard** (12 and 13): `KeyArea`, which also decides who has the keys, and lets everything go when the window stops being active or asks about closing.
5. **The overview** (14 and 15): `Overview` makes one picture for each track, size, and screen scale. The mouse seeks in it, and drags a paused deck's row. The cue point is marked in both.
6. **Tidying** (16): long names, and every colour from `Colors`.

## Where it differs from the plan

The spec is met as written. Compared with the plan:

- **Panel rows are 160 pixels high, not 200:** the maintainer's choice, so that the waveforms are higher.
- **What's held is let go when the question about closing is visible,** in `KeyArea`, not in `Backend::close()`, because the keys' hold ends there too.
- **A paused deck's row is drawn where it was sent to** before the engine has read that (`Transport::in_row()`), so it follows the hand without a delay.

## Known limits

- If a key and the mouse hold the same CUE, whichever is let go first ends the hold.
- A touch isn't taken from a control when the window stops being active, as the mouse is.
- With 2 decks, the bottom of the window is empty until the library goes there (step 6).
- There's no level meter yet: the engine has to publish levels first (decision 5).

## For `CLAUDE.md`

- `ctest` needs `-j`, or it runs one test at a time.
- A test that takes a picture while a modal `Popup` is open has to close it, or `asan` reports that Qt's dimming leaks.
- `ks_ui_qmllint` checks the QML in seconds, where `tools/lint.sh` reaches it only at its end.

## Protected paths

These need the `protected-paths-approved` label: the spec, this feature's acceptance tests, and the small amendments that the spec lists (ADR 0005, three earlier specs, and the tests that go with them), and `ci.yml`, which gives lint 90 minutes.

## Still to check by hand

- **The display's refresh rate:** on the Linux laptop and the MacBook, in `release`, 4 decks play for 10 minutes in a maximized window while controls are moved. `--frame-stats` shows at most 1 late frame in 1,000, and `ks-play` no late blocks.
- **A mix, on both machines:** two tracks are cued in the headphones, matched with tempo and nudge, and mixed, once with the mouse and once with the keyboard. CUE feels immediate, nothing clicks, and no control jumps.
