# Plan: deck-views

Written by the planning pass from `spec.md`. Each build pass takes the first unchecked task, ticks it when every check passes, and adds a note beneath it. A failed attempt is recorded as a note; three failed attempts on one task mean the loop writes `BLOCKED.md`.

Tasks 1 to 6 fill in `ks::ui_model`, without Qt: all of its acceptance tests pass after task 5. Tasks 7 to 16 build the window on it, one group of controls at a time. Requirements 21, 29, and 30 are already done. There are 16 tasks and a finishing pass, so the loop needs `--max-passes 20` or so.

Read **Learnings** before starting any task: it says which tests can't pass in the sandbox, and how to run one section of a window test.

## Tasks

### The model

- [x] 1. **Sliders** (requirements 16, 19, 20, and 22 to 24). (advances: **Sliders**, **In the hand**)
  - In `src/ui_model/controls.cpp`: `slider_position()`, `slider_value()`, `level_text()`, and `SliderControl`. Levels: gain is the position squared, so dB is `40 log10(position)`.
  - The centres must be exact (`1 + range × (2p − 1)`), and `reset()` sets the value itself, not one worked out from a position.
  - `SliderControl` keeps the hand's value; a drag goes from the clamped position. A movement that changes nothing, such as one past an end, sends nothing. An unsent value never expires, since a full ring may last; only a sent one does, after `kUnreadFor`. After `lose()`, `drag()` does nothing until the next `grab()`.
  - The rule "what was sent counts until it has been read, or for `kUnreadFor`" is needed again in tasks 4 to 6. Write it once, as a small private header `src/ui_model/unread.h`.
  - `level_text()` rounds to tenths before it chooses the sign, as `rate_text()` does.
  - Passes "Controls: sliders" and "Controls: the hand and the engine".
  - **Done (pass 1):** as planned; 2 of this feature's 17 acceptance tests pass, the two above. The rule about what was sent is `Unread<Value>`, in `<ks/ui_model/unread.h>`, which also has `kUnreadFor` now. It's a public header, not a private one, because the public classes have it as a member. `SliderControl` pushed against its end sends nothing and keeps a value beyond it, such as a rate of 1.5.
- [x] 2. **The keys, and how many decks are shown** (requirements 3, 26, and 27). (advances: **The keys**, **2 or 4 decks**)
  - `Keys`: the table as one `constexpr` array, and a map from place to what that key holds, for CUE and the nudges only. `release()` goes by place alone, so a deck that has been hidden meanwhile is still let go.
  - `DecksShown`: remembers the track IDs of decks 3 and 4. A track ID that's new, or a deck that plays, shows 4.
  - Passes "Controls: keys" and "Controls: decks shown".
  - **Done (pass 2):** as planned; 4 of this feature's 17 acceptance tests pass, all of "Controls". `release()` and `release_all()` return the press as it was made, so `fast` says whether it had Shift. The same track unloaded and loaded again shows 4 decks again.
- [x] 3. **The overview's arithmetic** (requirements 6, 7, and 9 to 11). (advances: **The overview**)
  - `src/ui_model/overview.cpp`. `overview_columns()` takes the coarsest level whose points are at most one column wide, and the highest of the points that touch each column. Work out the ranges in whole numbers (`std::uint64_t`), so that rounding can't lose a peak. With fewer points than columns, that's level 0.
  - `dragged_frame()` and `cue_x()` need `row_view()`'s scale, and the overview needs the length as `row_view()` counts it. Both are private to `waveform.cpp`: share them through a private header rather than copying them.
  - `time_left_text()` subtracts whole tenths, as shown, so that the time played and the time left add up to the length.
  - Passes "Overview: columns and positions".
  - **Done (pass 3):** as planned; 5 of this feature's 17 acceptance tests pass. The columns go by the track's frames, not its points, whose last one may be short. `src/ui_model/waveform_parts.h` shares the length and `row_scale()`, and `tenths.h` the tenths that `time_text()` shows. `overview_frame()` and `dragged_frame()` already stop at what has been decoded, so `Seeker` (task 6) needn't.
- [x] 4. **Tempo and nudge** (requirements 16 to 18 and 22). (advances: **Tempo and nudge**)
  - In `src/ui_model/transport.cpp`: `update()`, `sent()`, `lose()`, `set_tempo()`, `press_nudge()`, `release_nudge()`, and `tempo()`.
  - What a press asks for counts only from `sent()` on. If the caller couldn't send it, the engine's state is what shows.
  - A held nudge keeps the tempo it bends, and its release sends exactly that number, never the engine's rate divided by the factor. It outlives a change of track.
  - Before "Transport: cue and play" can pass, both this and task 5 are needed: one of its sections holds a nudge too. That's why this comes first.
  - Passes "Transport: tempo and nudge".
  - **Done (pass 4):** as planned; 6 of this feature's 17 acceptance tests pass. What a press asks for waits in `asked_`, which `sent()` applies and every later press or release clears: task 5 adds its playing, position, and cue point there. `release_all()` ends only the nudge so far. A release that can't be sent still ends the hold, and the engine's rate then shows.
- [x] 5. **CUE and PLAY** (requirements 12 to 15, 18, and 22). (advances: **CUE and PLAY**, **With the real engine**)
  - `press_cue()`, `release_cue()`, `press_play()`, `release_all()`, `cue_lit()`, and `play_lit()`. They decide by the state with whatever is unread laid over it: playing, position, and cue point each until its own command has been read.
  - Going back is `SetPlaying` 0, then `Seek`, and is sent on release whatever the state says. A held CUE remembers the track it began on, and another track, or an empty deck, ends it.
  - PLAY while CUE is held ends the hold, and sends `SetPlaying` 1: an absolute value, so harmless if it plays already.
  - Passes "Transport: cue and play" and "Transport: back to the cue point". All 8 model tests now pass.
  - **Done (pass 5):** as planned; 8 of this feature's 17 acceptance tests pass, all of the model's. `Transport` now has `playing()`, `position()`, and `cue()`, private, which are the state with what's unread laid over it: `seek_to()` (task 6) only has to set `asked_.position`, and `sent()` does the rest. What's unread outlives a change of track, because the engine will still read it. A release of CUE that can't be sent ends the hold, as for a nudge, and PLAY then lights if the deck plays on.
- [x] 6. **Seeking and switches** (requirements 9, 10, 14, 19, and 22). (advances: **Seeking**, **Every control**)
  - The acceptance tests' headers don't have these, but requirement 31 puts their logic here. They have unit tests only, in `tests/ui_model/`, added to `ks_ui_model_tests`.
  - `Transport::seek_to(frame)` returns the `Seek`, and its target counts as the position until it's read. Without that, CUE pressed just after a drag would set the cue point where the deck was before it.
  - A new `Seeker` (`<ks/ui_model/seeker.h>`), one per deck, with two holds:
    - **The overview:** grabbed and moved to an x; the line follows; letting go gives one target, through `overview_frame()`; cancelling gives none. Another track on the deck, or none, ends it for good, as for the row: otherwise letting go would seek in the new track.
    - **The row:** grabbed with the position at that moment. Each move gives the total distance from there, not a step, so nothing adds up. It gives at most one target per frame, the latest, and keeps it if the ring is full. It ends for good once the deck plays (counting an unread PLAY) or has another track, and doesn't start on a deck that plays or is empty.
  - A `Switch` in `controls.h`, for `PHONES` and the crossfader's side: the engine's value, or the one sent until it's read. Two quick presses of `PHONES` must be on and then off.
  - Unit tests: every rule above, a lost ring during each hold, 500 ms without an answer, and CUE straight after a drag.
  - **Done (pass 6):** as planned; still 8 of this feature's 17 acceptance tests pass, since none covers this without the window. `Seeker` takes `Transport::state()`, which is new: the deck with its unread playing, position, and cue point laid over it, for the window's lines and marks too. For tasks 7 and 15: call `Seeker::update()` once per frame, and again after a button's commands have been sent; and before a press of CUE or PLAY, send the row's waiting target (`to_send()`), or the cue point misses the last movement. A row's movements are still sent after it has been let go. While the overview is held, its line stands at `overview_target()`.

### The window

- [x] 7. **The backend's parts** (requirements 22, 24, 25, and 31). (advances: **Every control**, **Disabled**)
  - Nothing looks different after this one. `Deck` moves out of `backend.h` into `src/ui/deck.h` and `deck.cpp`, and gets its `Transport`. PLAY goes through it.
  - One small class sends for everybody: a button's commands in order, stopping at the first that fails and reporting why in the session's line, as `play_or_pause()` does now; or one value for a slider, quietly. It calls `sent()` with the last sequence number only if all of them went.
  - Each frame, in this order: read the state; if it was read whole, update everything that waits for an answer, with `last_sequence` from `snapshot_.clients[controls_->slot()]`; then send what's waiting, at most one command per slider; then show. `refresh()` is also called by other events, so sending belongs in `draw_frame()` and in the idle timer (which covers a window out of sight), not in `refresh()`.
  - `lose()` on everything in `on_connected()`, and whenever there's no ring or the engine has gone. Not in `on_lost()`: after a supervisor crash, the ring still works.
  - **Done (pass 7):** as planned; still 8 of this feature's 17 acceptance tests pass, since the window has no new items yet. The QML calls the `Deck` itself (`press_play()`), which sends through `Sender` (`sender.h`) and says `worked()`, so that the window shows it at once. `Sender::press()` is for buttons, and `Sender::send()` for sliders and seeks; nothing uses the second yet. **Still to do in task 10, with the first thing that waits:** `refresh()` reads and shows in one go, so give `draw_frame()` and the idle timer a step of their own: `read_state()`, send if `can_send()`, then `show()`. `Deck::start_over()` forgets the last session's state, and `Deck::lose()` only what's held or awaited: new parts of a deck go into both. Tests of the window that run in the sandbox go in `tests/ui/controls_test.cpp` (`ks_ui_controls_tests`), which has the acceptance tests' `Stage`.
- [x] 8. **The window's frame** (requirements 1 to 6). (advances: **The layout**, **Every control**)
  - `Main.qml`: the header with `outputText`, `showTwo`, and `showFour`; the waveforms; a panel for each deck around an empty mixer strip; `sessionLine`; and `library` with `deckNPath` and `deckNLoad` for all 4 decks. Opens at 1280 × 800, minimum 1152 × 720.
  - `DeckView.qml` is replaced by `DeckPanel.qml` (texts, and PLAY for now) and `LibraryPlace.qml`. New files go in `src/ui/CMakeLists.txt`.
  - `DecksShown` in the `Backend`, updated once per frame and bound to `Waveforms.decks`. `RowLabel` divides by the rows shown, not by 4.
  - Hidden panels are hidden, not unloaded: earlier tests read `deck3Name` without showing deck 3.
  - Every text has a fixed or bounded width and is elided, or the layout test finds it over its neighbour. The session's line has room for two lines reserved all the time, so that a message doesn't move the controls in the middle of a mix.
  - A size budget that fits 720 pixels with 4 decks: about 36 for the header, 36 for the session's line, 120 for the library, and 160 for each row of panels, which leaves about 200 for the waveforms. (200 for each row until the maintainer's review after pass 9: with 4 decks, the waveforms had only 32 pixels each in the smallest window.)
  - `DeckText` is built with designated initializers in an earlier acceptance test, so the time left is a value of its own in `Deck`, not a new member there.
  - Passes the section "2 or 4 decks", but for its key press.
  - **Done (pass 8):** as planned; still 8 of this feature's 17 acceptance tests pass. All of the section "2 or 4 decks" does: its key press expects nothing, and no key does anything yet. "Panels: the layout" now stops at `mainLevelText`, the first item that's missing. Where things go: a panel is 152 high (192 until the review after pass 9), and 472 wide in the smallest window. Its texts take the top 54 or so, and `deckNPlay` is at the bottom left, so the overview, the transport, and the mixer's controls have what's between, best with the channel's controls in a column on the right. The strip between the panels is a plain `Rectangle` called `strip` in `Main.qml`, 176 wide and as high as the panels, for `MixerStrip.qml` (task 11): with 2 decks, that's only 152, for four sliders and two texts. `showTwo` and `showFour` are `Button`s with a `lit` of their own, until `DeckButton` (task 9). `Backend::set_decks_shown()` takes the changed `DecksShown`, and says so if it differs. A new connection forgets the tracks on decks 3 and 4, so that one with the same ID shows 4 decks again. `kPanelColor` is new.
- [x] 9. **The transport's buttons** (requirements 12 to 15 and 17). (advances: **Every control**)
  - `DeckButton.qml`, for every button in the window: `lit`, a signal for down (with whether Shift is held) and one for up, reachable by Tab, and Space works it when it has the focus (its repeats don't count). Built on a `MouseArea`, because a Qt Quick Controls `Button` doesn't say which modifiers came with a press. A cancelled press is an "up".
  - `deckNCue`, `deckNPlay`, `deckNSlower`, and `deckNFaster`, acting on the press, not the click.
  - The platform reports a quick second press as a press and then a double-click. Handle the double-click so that it neither counts as a press nor falls through to what's beneath.
  - Passes the first two lines of "a quick second press" and, but for the slider's position, "the transport, by mouse".
  - **Done (pass 9):** as planned; still 8 of this feature's 17 acceptance tests pass. Those two sections now stop only at `deckNPhones` and `deckNTempoSlider`. `DeckButton` has `pressed(shift)`, `released`, and `held`; whichever of the mouse and Space held it first is the one that lets it go. It also lets go when it's disabled or hidden, or, for Space, when it loses the focus. `showTwo`, `showFour`, and `deckNLoad` are `DeckButton`s too, so they act on the press; the closing question keeps its `Button`s. The transport is a row at the panel's bottom left, about 234 wide. **For task 13:** until `KeyArea` does it, a `DeckButton` takes the focus itself when it's clicked, so Space still presses what was clicked last: remove that line then. A button disabled in the hand calls back into the `Backend` while it's in `show()`, which would be a binding loop, so `show()` then waits and shows once more: a slider's `worked()` can rely on that.
- [x] 10. **Sliders, and the tempo** (requirements 16, 17, and 22 to 24). (advances: **Every control**, **In the hand**)
  - `SliderValue`, a `QObject` in `src/ui/` around `SliderControl`: `position`, `text`, and what the hand does. `HandSlider.qml` passes on the mouse and the wheel, and has `position` and `travel`. It is upright if it's taller than wide.
  - Drags are relative to the last move. Wheel clicks are `angleDelta / 120` as a real, for touchpads. With Shift, some platforms turn a vertical wheel into a horizontal one, so take x when y is 0.
  - `deckNTempoSlider`: the engine's value for it is `Transport::tempo()`, and what it sends goes through `set_tempo()`, so that it works during a nudge. Tell both the slider and the transport the sequence number. If `set_tempo()` returns nothing, because the deck has emptied, call the slider's `lose()`, or it would ask again in every frame.
  - Passes "the transport, by mouse", and the tempo's parts of the slider sections.
  - **Done (loop pass 1 after the review):** as planned; still 8 of this feature's 17 acceptance tests pass. The section "the transport, by mouse" does, and the slider sections now stop at `deck1Fader` and `deck3Trim`. Whoever owns a `SliderValue` sends it: `Deck::send_waiting()` does for the tempo, and `Backend::work()` calls that once per frame, or from the idle timer, between reading and showing. **For task 11:** give the mixer the same calls: `follow()`, a `send_waiting()` in `refresh_and()`, `lose()`, `start_over()`, and `show()`. `SliderValue::text()` already gives the trim's and the levels' dB, and `HandSlider` takes `label` and `centred`. In each panel, 132 pixels at the right (`channel_width`), from below the title (y 34) to the bottom (144), are kept free for the channel, but the texts under the title end at x 376 and y 54: beside them, in the smallest window, only about 80 are free. A fader about 24 wide and 100 high there leaves about 100 for the rest. Cue and Play are 64 wide now, and the nudges 32, so that the tempo's slider has 100 pixels in the smallest window. **For task 13:** `HandSlider` takes the focus itself when it's pressed, like `DeckButton`: remove that line too. **For task 16:** the unit tests of a full ring and of a window that isn't drawn are written, for the tempo's slider.
- [x] 11. **The mixer** (requirements 19 to 21 and 23). (advances: **Every control**)
  - In each panel: `deckNFader`, `deckNTrim`, `deckNTrimText`, `deckNPhones`, and `deckNSideA`, `deckNSideThru`, and `deckNSideB`. In `MixerStrip.qml`: `mainLevel`, `headphoneLevel`, `cueMix`, `crossfader`, `mainLevelText`, and `headphoneLevelText`.
  - They need a ring, but no track.
  - Passes every section of "Panels: every control" except "by key" and the key press in "2 or 4 decks".
  - **Done (loop pass 2 after the review):** as planned; still 8 of this feature's 17 acceptance tests pass. Every section of "Panels: every control" does but "by key". "Panels: the layout" now fails only for want of `deckNOverview`, and "Panels: disabled controls" for that and the keys. `Backend::mixer()` is a `Mixer` (`mixer.h`), with a `Channel` for each deck, which has the same calls as a `Deck`. **For task 12:** the headphones' key calls `Channel::press_phones()`, which does nothing if it can't work, and the crossfader's keys go to `Mixer::crossfader()`. `SliderValue` has no `move()` yet, and it, like `reset()`, doesn't check whether anything can be sent, so check `Mixer::can_work()` first. **For task 13:** letting go of every slider needs the mixer's too. **For task 14:** in the smallest window, the overview has x 8 to 324, and y 56 to 104, in the panel: the channel is to the right of that, its trim's value beside the length. A new unit test, "Mixer: it fits into the smallest window", checks the panel's and the strip's items against each other, and saves a picture with `KS_SAVE_PICTURES`: the overview's belong there too.
- [ ] 12. **The keyboard** (requirements 26 to 28). (advances: **The keys**, **Every control**)
  - `KeyArea`, a C++ `QQuickItem` in `src/ui/`, replaces the `Item` called `keys` in `Main.qml`, and stays the ancestor of every control, so that keys which a control doesn't take reach it. It has to be C++: QML's key events don't have the native virtual key.
  - A key's place is `nativeScanCode()`, or `nativeVirtualKey()` where that's 0. Its character is `key()` where that is one: `Qt::Key_A` is `'A'`, and those from 0x01000000 aren't characters.
  - Presses are ignored, not accepted, with Ctrl, Alt, or Meta, and when they aren't ours, so that Tab still works. Releases always count, whatever the modifiers. X11 sends a release before each repeat, marked as one: ignore it.
  - **While a field has the focus, take no presses,** even ones that the field lets through. The tests' key events have no text, so a field ignores them and they arrive here. Go by the active focus item's `ItemAcceptsInputMethod` flag.
  - The crossfader's keys go through its slider's `move()` and `reset()`.
  - Passes "Panels: every control".
- [ ] 13. **Who gets the keys, and letting go** (requirements 27 and 28). (advances: **The keys' owner**)
  - A press of the mouse anywhere gives the keys back to the window. Do it in one place: `KeyArea` watches its window's events, and takes the focus before the press is delivered, so that a field that's pressed then takes it for itself. Only if the focus is inside `KeyArea` (not in the closing question), and not if the press is on the field that has it already, which would lose its selection.
  - Everything held is let go when the window stops being active (`QWindow::activeChanged`), and in `Backend::close()` when it returns that the user must be asked: CUE, nudges, sliders, and both kinds of seek.
  - **A control that's disabled while it has the focus** mustn't leave the keyboard dead. Qt then gives the active focus to the window's `contentItem`, `KeyArea`'s parent, so no key reaches `KeyArea`, and a held CUE would miss its release. An example: Tab to `showTwo`, then `X`: deck 3 plays, and `showTwo` is disabled. So when the window's `activeFocusItem` becomes its `contentItem`, or null, `KeyArea` takes the focus, unless the closing question is open. Don't make `KeyArea` a focus scope instead: taking the focus would then give it back to the field that had it. (Checked by the maintainer's review with Qt 6.12.1.)
  - A unit test of that example, in `tests/ui/`, with a session that the test makes up, so that it runs in the sandbox: after `X`, the keys still work, and a CUE held by key while the focused control is disabled is still let go by its key.
  - `Tab` reaches every control.
  - Passes "Panels: who gets the keys", but for its clicks on `deckNOverview`, which task 14 adds.
- [ ] 14. **The overview's picture** (requirements 7 and 8). (advances: **The overview's picture**)
  - `Overview`, a C++ `QQuickItem`: the picture is a `QImage` of `overview_columns()`, one column per device pixel, made in `updatePolish()` when the track's waveform, the size, or the screen's scale changes, and shown with an image node from `QQuickWindow::createImageNode()`, which Qt's software renderer can draw. `pictures` counts the pictures made.
  - The bands are drawn as in `src/ui/shaders/waveform.frag`: about the middle, each over the one before, on `kRowColor`.
  - The dimming and the two lines are plain rectangles over it. Their places are rounded to device pixels before they're compared, so that nothing changes until they move by one. A line's middle is its place.
  - The position is the engine's published one, or the seek's target until that's read, not the waveforms' smoothed one.
  - Passes "Panels: the overview", but for "the cue point in the row", and all of "Panels: who gets the keys".
- [ ] 15. **Seeking, and the cue point in the row** (requirements 9 to 11). (advances: **Seeking**, **The overview's picture**)
  - The mouse on the overview, and on each row, passed on to the deck's `Seeker`. The rows' `MouseArea`s don't handle the wheel, so it still zooms.
  - `deckNRowCue`: `cue_x()` with the same position, from the same `Playhead::advance()` call, as the row in `draw_frame()`, and set there. Never from a binding that's evaluated a frame later (requirement 11).
  - Passes "Panels: seeking" and "Panels: the overview".
- [ ] 16. **Disabled controls, the layout, and tidying** (requirements 1, 4, 25, and 32). (advances: **Disabled**, **The layout**)
  - What's left of "Panels: the layout" and "Panels: disabled controls", at every size, with 2 and 4 decks.
  - Look at the window: `cmake -E env KS_SAVE_PICTURES=<an existing folder in build/>` with the section "its colours, and the part that has been played" writes pictures of it, which the Read tool can show. Say in the note what they look like.
  - Every colour in the QML is from `Colors`. Bring the comments up to date: the object names in `<ks/ui/window.h>`, and whatever still says that step 5 replaces it.
  - Unit tests for what the acceptance tests leave out: a slider moved while the ring is full is sent once there's room, and commands go out while the window isn't drawn.
  - Passes every "Panels" test.

## Decisions

Readings of ambiguous requirements, and why each was chosen.

- **A row of panels is 160 pixels high** (the maintainer's decision, after pass 9), so that with 4 decks each waveform has 52 pixels in the smallest window and 72 at 1280 × 800. Tasks 10, 11, 14, and 16 fit their controls into that, and don't make the panels higher: between the texts, which end at about 54, and the buttons, which begin at 108, there are about 50 pixels for the overview.
- **A seek in the overview that's interrupted is dropped,** when the window stops being active or the question about closing opens. Requirement 9 seeks when the user lets go, and requirement 27 says that everything held is let go, but a deck that's playing to an audience shouldn't jump because another window came to the front.
- **A button whose command can't be sent isn't tried again,** a release of CUE or of a nudge included: requirement 24 repeats only the sliders, and says that a button says why. The ring holds 256 commands, so it's only full once the engine has stopped reading, and 2 s later the window treats the engine as gone.
- **Buttons act on the press,** not on the click: CUE and the nudges have to, and the rest then feel the same.
- **A drag that leaves a button doesn't let it go;** releasing the mouse button does. The spec's *hand* is a mouse button held down on a control, and a hand drifts.
- **In the overview, the line stops at what has been decoded,** even if the hand goes further: it stands where letting go would seek to.
- **Zooming, or a new tempo, while a row is dragged** doesn't move the track: the distance so far keeps its old scale, and the rest has the new one.
- **A focused slider doesn't answer to the arrow keys.** Requirement 28 only says that Tab reaches every control, and requirement 26's table has no arrows. Worth raising in the handoff.

## Learnings

What a later pass, or the maintainer, should know.

- **What fails in the sandbox before any work** (`debug`, at the commit before this one):
  - **`-LE acceptance`:** 7 of 467, all of which open a socket: "Peer: its process ID", "Show window: the answers", "Supervisor signals: none interrupts real-time code", three called "Analyses: …", and "Keys: back from a field".
  - **`-L acceptance`, earlier features:** 213, which need a Unix socket, `kool_spin`, a private PipeWire, or an X server.
  - **This feature:** all 17. "Deck views: the crossfader's sides" and "Renderer: two rows" fail only because of the sandbox: their code is done.
- **So, in a pass,** "every check passes" means that nothing outside that list fails. Compare names, not only counts. `CLAUDE.md` says that these failures aren't the loop's to fix; they aren't a failed attempt, and aren't a reason to stop before the last task.
- **At the end,** three of this feature's tests can't have passed: the sides, "Deck views: a real session", and "Renderer: two rows". Do as the BPM tuning loop did (`git show db3c06f`): write `BLOCKED.md`, asking the maintainer to run the full workflows outside the sandbox before `pr-description.md` is written.
- **The loop never sees the earlier window tests pass,** so be careful with what they use. They find items by name: `deckNName`, `deckNState`, `deckNPosition`, `deckNLength`, `deckNRate`, `deckNPath`, `deckNLoad`, `deckNPlay`, `deckNTempo`, `deckNWaveform`, `waveforms`, `waveformsText`, `outputText`, `sessionLine`, `closeKeep`, and `closeStop`. Those names, and what the items say, must hold after every task. `tests/ui/keys_test.cpp` clicks on `deck2Name` and on `waveforms` to take the keys from a field, and sends keys whose native codes are all 0.
- **One section of a window test:**

      build/debug/tests/acceptance/deck-views/ks_deck_views_panels_acceptance_tests "Panels: every control" -c "the transport, by mouse"

  The section's name must be exact, comma included. With a wrong one, nothing in it runs, and the test still says "All tests passed". CTest only knows whole tests, so note in the plan which sections pass.
- **`Stage` works in the sandbox:** the window opens offscreen, and its frames advance. The rows themselves aren't drawn there (Qt's software renderer), but everything else is.
- **The state's order is safe:** the engine publishes the decks and the mixer before the status block, and `read_state()` reads the status block first. So a command that the status says has been read already shows in the decks.
- **How long the tests took:** about 7 minutes for all of `debug`, as four `ctest` commands at once with `-j 4` each (`-LE acceptance`, and `-L acceptance` in thirds with `-I 1,,3`, `-I 2,,3`, and `-I 3,,3`). Many of the failures are 30 s waits, for PipeWire or an X server. Each `ctest` overwrites `LastTest.log`, so read a failure from the command's own output. `-LE acceptance` takes under a minute in every preset, so run it first; only `-L acceptance` is slow. The baseline must finish before `debug` is rebuilt, but the code can be written, and `asan` and `rtsan` built and tested, while it runs.
- **Comparing names:** `ctest … -Q -O build/base1.log` keeps a run's results, where `>` is refused. `grep -hoE -- ' - .*\(Failed\)' build/base1.log … | grep -hvF -f - build/new1.log …` then leaves only what failed newly, whatever the tests' numbers are now.
- **"Worker: analysis streams"** takes about 90 s by itself in `debug`, and can fail while `tools/lint.sh` uses every core. Run it alone before believing a failure.
- **Lint takes over 10 minutes,** so run it in the background, and through `grep --line-buffered -E "error|Info:|lint:|^== "`, which shows a formatting mistake within seconds, not `tail`, which cuts off clang-tidy's errors. Its line about an unused import in `Main.qml` is only information, and was there before pass 1. The mistake that it finds most easily is `a + b * c` without parentheses around the product.
- **Check the QML before linting:** `cmake --build build/debug --target ks_ui_qmllint` takes seconds, where lint reaches `qmllint` only at its end. A file with inline components needs `pragma ComponentBehavior: Bound`, and an id mustn't be a property's name, such as `left`.
- **`qmlformat` never breaks a line at `?` or `:`,** and makes a long conditional unreadable: give its parts names, so that it fits into 100 columns. Lint's own filter above hides its differences; with `^[+-]` in it too, they show.
- **All the tests at once:** the three `-LE acceptance` runs (`debug` and `asan` with `-j 3`, `rtsan` with `-j 2`) and the three thirds of `-L acceptance` (`-j 4` each) can all run at the same time, in one go of about 8 minutes, with no failure that isn't the sandbox's, but for one, once: "run(): --out renders the script and prints the report" writes a file with a fixed name in the temporary directory, which another preset's run of the same test can delete first. Run that preset again by itself then. Lint uses every core, so it runs by itself.
- **Before linting, stage a QML file that was added, renamed, or deleted:** `tools/lint.sh` takes its list from git's index, and fails at its very end if a file there is gone.
- **`-O` writes its log only when `ctest` ends,** so an old log looks finished while a run is still going: wait for the run itself, not for the file, before rebuilding `debug`. The last pass's own final logs are a baseline too, if nothing has changed since.
- **Only `debug`, `release`, and `asan` build the UI.** `rtsan` still builds and tests `ks::ui_model`.
