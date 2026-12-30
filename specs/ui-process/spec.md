# Feature: The UI process

- **Status:** Approved by the maintainer on 2026-12-26, including the four decisions at the end. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (step 3 of ADR 0005 §11)
- **Built by:** interactive

## Goal

`kool_spin --ui` opens a window that shows what the decks are doing, and can load, play, and pause. If that window's process crashes or hangs, the music doesn't notice, and a new window with the correct state replaces it. Closes the roadmap's first Phase 3 exit criterion, `kill -9` on the UI.

## Context

- **Decisions that apply:** ADR 0005 §3 (the UI process), §4 (what the UI knows, and its threads), and §10 (`ks::ui_model`, and which presets build Qt). ADR 0003 §12 (a supervisor crash). ADR 0002 (the supervisor uses the standard library only, and nothing in the audio path waits for another process).
- **What exists:**
  - **`ks-ui`** opens an empty window and connects to nothing (`specs/qt-build/spec.md`).
  - **`kool_spin`** starts and restarts the engine, and starts workers. It opens its socket at the engine's first `Ready`. It knows every loaded track's path, for the journal, and tells no client.
  - **`ks::client::Session`** is used from one thread at a time, and each request blocks until its answer: up to 30 s for a load. It ignores a message from the supervisor that answers nothing. After the connection is lost, its ring and the engine's state still work.
  - **`Session::snapshot()`** tries for up to 10 ms if a block doesn't read cleanly, which is most of a frame.
- **What we found while writing this:**
  - **Wayland** only lets a program raise its own window with a token from the program the user has just used. A launcher gives the token to what it starts, in `XDG_ACTIVATION_TOKEN`: here, to the second `kool_spin`, not to `ks-ui`. Qt reads that variable again each time a window asks to be activated, so `ks-ui` can use a token that arrives later by setting it. Without a token, the desktop decides; GNOME may show a notification instead.
  - **`opens_window.sh`,** one of step 2's tests, runs `ks-ui` with the default runtime directory. From this step on, that would connect it to the developer's own session.
- **This spec amends:** `specs/qt-build/spec.md` requirements 12 and 15, and that one test, which gets a runtime directory of its own; `specs/processes/spec.md` requirements 13, 16, 18, and 19; and ADR 0005 §3, for requirements 14 to 17 and 21 here.
- **Terms:** the *UI* is a `ks-ui` process. The supervisor's *own* UI is the one it started. A UI is *attached* once the supervisor has accepted it as the session's UI (requirement 3).

## Requirements

### The protocol

1. **New messages,** all between the supervisor and a client that has said `Hello`:

   | Type | Number | Body | Descriptors | Request ID |
   |---|---|---|---|---|
   | `AttachUi` | 36 | Empty | 0 | Non-zero |
   | `UiAttached` | 37 | Empty | 0 | The `AttachUi`'s |
   | `ShowUi` | 38 | Activation token: text (0 to 256) | 0 | Non-zero |
   | `UiShown` | 39 | Empty | 0 | The `ShowUi`'s |
   | `WatchDecks` | 40 | Empty | 0 | Non-zero |
   | `DeckFiles` | 41 | For each of the 4 decks, a track ID (64 bits) and a path: text (0 to 4096) | 0 | The `WatchDecks`'s, or 0 |

   In `DeckFiles`, an empty deck has track ID 0 and an empty path, and any other has both, with a path that starts with `/`. Anything else is refused.
2. **Existing messages, in a new direction:** the supervisor sends `Ping` and `Stop` to an attached UI, which answers with `Pong` and `Done`. It never sends either to another client.
3. **`AttachUi`:** a client says that it's the UI. There is one UI per session:
   - while the supervisor's own UI runs, only that process may attach. The supervisor recognizes it by the process ID of the socket's peer (`SO_PEERCRED` on Linux, `LOCAL_PEERPID` on macOS);
   - otherwise, the first to ask is accepted, so that a developer can start `ks-ui` by hand.

   Anyone else is answered with `Error` `Refused`, text `another UI is running (process <n>)`.
4. **`WatchDecks`:** the supervisor answers with `DeckFiles`, and sends that client another, with request ID 0, each time it changes. A deck's entry is the track that the supervisor last gave the engine for it, unless the engine has refused, unloaded, or released that track since. The change is sent when the supervisor gives the engine the track, not when the engine answers. Tracks restored from the journal, and loads by other clients, count like any other.

### Starting and watching the UI

5. **`kool_spin --ui`** starts `ks-ui` at the engine's first `Ready`, in the same pass of its event loop in which it opens its socket. Without `--ui`, nothing changes.
6. **How it's started:** the `ks-ui` next to `kool_spin`, or `--ui-program <path>`, for tests. It gets `--runtime-dir <dir> --log-fd 3`, and a log segment as descriptor 3, which the supervisor drains into `ks-ui.log`, as it does for the engine. The segment is kept across restarts. It inherits the environment, and leads its own process group.
7. **When its own UI ends** while the session is running, whatever its exit status, the supervisor says how it ended and starts another at once. The third end within 30 s (`--crash-window`) is the last: it says `ks-ui keeps failing; not restarting it (kool_spin --ui tries again)`. The music plays on, and every other client works as before.
8. **A launch without a window:** if the UI gives up like that before any UI has attached in this session, and no deck is playing, `kool_spin` stops, with exit status 1. Otherwise, a launch from the desktop would leave a program running that nobody can see.
9. **Hangs:** the supervisor sends its own attached UI a `Ping` every 1 s, unless one is still unanswered. After 10 s without an answer (`--ui-hang-timeout`, for tests), it kills the UI with `SIGKILL`, and requirement 7 follows. The same goes for a UI of its own that hasn't attached 30 s after it was started or lost its connection (`--ui-start-timeout`, for tests).
10. **Time the supervisor itself didn't run doesn't count** in requirement 9: a pass of its event loop that comes more than 1 s after the last one adds 1 s. A laptop that wakes from sleep doesn't lose its window.
11. **A UI started by hand** is attached, but never pinged, killed, or restarted, so that it can sit at a breakpoint.
12. **The engine isn't involved:** the UI starting, ending, or hanging sends the engine nothing except the `Detach` and `Attach` of its command ring.

### `kool_spin --ui` while a session is running

13. **It asks the running supervisor for its window,** instead of failing because another supervisor holds the lock. It connects as a client, waits while the session is still starting, and sends `ShowUi` with `XDG_ACTIVATION_TOKEN`, if it has one. Then:
    - **with a UI attached,** the supervisor passes `ShowUi` on, the UI brings its window to the front, and its `UiShown` is passed back;
    - **with its own UI still starting,** the supervisor answers once it has attached;
    - **with none,** the supervisor starts one, forgets the earlier crashes, and answers once it has attached. From then on it's the supervisor's own.

    The second `kool_spin` exits with 0 at `UiShown`. If the UI ends first, or 45 s pass, it says why and exits with 1. It says on standard error that its other options, if there are any, had no effect. A session in another runtime directory is refused as today.

### Stopping, and losing the supervisor

14. **When the session stops,** for any reason that fades the engine out, the supervisor sends `Stop` to the attached UI, which answers `Done` and exits with 0. A UI of its own that hasn't attached gets `SIGTERM`. One that is still there at the engine's stop deadline (2 s) is killed. The supervisor never waits for the UI before it stops the engine.
15. **When the supervisor ends without stopping the session,** because it crashed or because the engine kept failing (exit status 3), the UI stays open, and says so (requirement 25). It tries to connect again every second.
16. **When it reaches a supervisor again,** it says `Hello` and attaches from the start, with a new ring and new state. If it's refused, because a relaunched `kool_spin --ui` has started a UI of its own, it exits with 0. So a relaunch never leaves two windows, and one without `--ui` gets the old window back.
17. **A connection that is lost while the supervisor lives,** which would be a bug in one of the two, is handled the same way.

### `ks-ui`

18. **Command line:** `ks-ui [--runtime-dir <dir>] [--log-fd <n>]`, besides Qt's options and `--help`. A wrong argument is a usage error, with status 2. Without a supervisor to connect to, it opens its window and keeps trying, as in requirement 15.
19. **Its log:** its own lines and Qt's messages go into its log segment, or to standard error without one. The log is open before Qt starts, so a missing display is in the log. When it has attached and has its first whole state, it writes one line for each loaded deck, such as `showing deck 1: playing /music/a.wav at 12.3 s`, or `showing no loaded deck`.
20. **Threads:** the main thread never does I/O on the socket and never waits for an answer. A second thread owns the session, and the two pass values through Qt's queued calls. The main thread reads the engine's state and writes to the command ring itself.
21. **`Pong` comes from the main thread:** the session's thread passes the `Ping` on, and answers only once the main thread has. The main thread does this from its event loop, not when it draws, so a window that is minimized, covered, or on another workspace still answers.
22. **`ks::client` gains** what this needs, without Qt, and `ks-play` and `ks-library` keep working as they are:
    - requests that don't wait: `AttachUi`, `WatchDecks`, load, unload, and stop, whose answers come, with everything the supervisor sends by itself, from one call that returns the next event;
    - the socket's descriptor, to wait on;
    - the ring and the state, separated from the session, for another thread to use;
    - a read of the state that tries each block once, and leaves what it can't read as it was.

### The window

23. **What it shows,** as plain text, for each of the 4 decks: the file's name, or `empty`; whether it's playing, paused, or waiting for the decoder; the position and the length; and the rate as a percentage. Above them: the output's state and sample rate. The state is read once per displayed frame. (Step 5 moves it into the deck panels and the header: `specs/deck-views/spec.md`.)
24. **The engine's state is the truth.** What the window shows never comes from what was last asked for. The file's name comes from the `DeckFiles` entry with the track ID that the engine reports; until there is one, the deck shows `track <id>`.
25. **A line for the session's state:** nothing while all is well, and otherwise one of:
    - `Connecting to kool_spin…`;
    - `kool_spin has crashed. The music plays on, and play and pause still work, but nothing can be loaded. Starting kool_spin again stops the music.`, while the engine's heartbeat still moves;
    - `kool_spin has stopped. Start it again.`, once the heartbeat has stood still for 2 s;
    - what the last failed request said, such as `Can't load on deck 2: it isn't a regular file`, until the next request.
26. **Controls,** for each deck: a field for a file's absolute path, a Load button, and a Play/Pause button. Load is disabled without a supervisor, and while that deck has a load in flight. Play/Pause is disabled on an empty deck, and without a ring. They have no other function: step 5 replaces them all. (It keeps the path field and Load, in the library's place, until step 6.)
27. **Closing the window** ends the session (ADR 0005 §3):
    - if a deck is playing, it asks first: `Music is playing. Stop it and quit?`, with `Keep playing`, which is the default and what Escape does, and `Stop and quit`;
    - it then sends `Stop`, hides the window, and exits with 0 at `Done`, when the connection ends, or after 5 s;
    - without a supervisor, but with an engine that still runs, it asks the same question, pauses every deck through its ring, and exits. The engine stays, silent, until the next launch stops it.
28. **`ks::ui_model`,** a library without Qt, decides requirements 24, 25, and 27, formats what requirement 23 shows, and keeps the first-state line of requirement 19. Every preset builds and tests it.
29. **No new dependency.** The window uses Qt Quick Controls with the Basic style, which `tools/qt.sh` already installs. Nor does it need Qt's private headers: for the token of requirement 13, on Wayland, `ks-ui` sets `XDG_ACTIVATION_TOKEN` in its own environment before it asks for its window to be activated.

## Acceptance criteria

The tests are in `tests/acceptance/ui-process/`. All of them use the paced backend and directories of their own. Those of the supervisor use `ks_ui_probe`, a stand-in for `ks-ui` without Qt that crashes, hangs, or never attaches when told to, so they run in every preset, `tsan` included. Those with the real `ks-ui`, or a window, run on the `offscreen` platform where `KS_BUILD_UI` is on. As always, a deadline only catches a hang.

The protocol (`messages_test.cpp`):

- [x] `[auto]` **Messages:** each new type survives encoding and decoding, and bad ones are refused: a `DeckFiles` with a path and no ID, an ID and no path, or a relative path, and a token of 257 bytes. The protocol's fuzz target covers the new types. (test: "UI messages: round trips and refusals")

The supervisor (`supervisor_ui_test.cpp`):

- [x] `[auto]` **Starting:** with `--ui`, the UI is started once, after the engine's `Ready`, with the arguments and descriptors of requirement 6 and no others, and its lines are in `ks-ui.log`. Without `--ui`, none is started. (test: "UI process: started with --ui")
- [x] `[auto]` **One UI:** while the supervisor's own UI runs, `AttachUi` from another process is refused with its process ID, before and after its own has attached. Without one, a UI started by hand is accepted, and a second is refused. (test: "UI process: only one attaches")
- [x] `[auto]` **Watching the decks:** `DeckFiles` follows a load by another client, a load that replaces it, a refused load, an unload, an engine restart, and a clean restart. A restored session's tracks are in the first answer. (test: "UI process: what is on the decks")
- [x] `[auto]` **Crashes:** a UI killed twice is replaced twice. The third end within the window is the last, and the message says so. A deck plays throughout, the engine keeps its process ID, and `ks-play` still works. (test: "UI process: the crash-loop guard")
- [x] `[auto]` **Never a window:** a UI that always exits before it attaches ends `kool_spin` with status 1 if nothing plays, and doesn't if a deck is playing. (test: "UI process: a launch without a window")
- [x] `[auto]` **Hangs:** a UI that stops answering pings is killed and replaced, and so is one that never attaches. One that answers late, but in time, is left alone, and so is one started by hand that never answers. (test: "UI process: hangs")
- [x] `[auto]` **Time asleep:** `kool_spin` itself is stopped with `SIGSTOP` for longer than the hang timeout, while a ping is unanswered. After `SIGCONT`, the UI answers, and isn't killed. (test: "UI process: a supervisor that didn't run")
- [x] `[auto]` **A second launch:** `kool_spin --ui` during a session passes its token to the attached UI and exits with 0. With no UI, and after the guard has given up, it starts one, which is then restarted if it's killed. With a UI that always fails, it exits with 1. Without `--ui`, a second launch is refused as before. (test: "UI process: a second launch")
- [x] `[auto]` **Stopping:** the UI gets `Stop` when the session stops, whether by a client or by `SIGTERM`. One that ignores it is killed by the deadline, and `kool_spin` still exits with 0. No process is left. (test: "UI process: stopping")

The client library and the model (`client_test.cpp`, `model_test.cpp`):

- [x] `[auto]` **Events:** a `Ping` and a `DeckFiles` that arrive while a load is in flight are returned at once, before its answer. The ring and the state work on another thread, and outlive the session. A read of the state with one block held mid-write leaves that block as it was, and updates the others. (test: "Client: events")
- [x] `[auto]` **The model:** what each deck shows for every combination of the engine's state and `DeckFiles`, in either order of arrival; NaN and infinite values; the session's line; and what closing the window does. (test: "UI model")

The real UI (`window_ui_test.cpp`, `chaos_ui_test.cpp`):

- [x] `[auto]` **The window follows the engine:** in a session in which another client has loaded and played a track, a newly opened window shows its name, that it plays, and a moving position. When that client pauses it, changes its rate, or unloads it, the window follows. (test: "UI window: follows the engine")
- [x] `[auto]` **Its controls:** Load and Play/Pause, clicked in the window, load and start a deck. A file that doesn't exist gives the supervisor's reason. (test: "UI window: its controls")
- [x] `[auto]` **Closing it:** with a deck playing, it asks, and `Keep playing` changes nothing. `Stop and quit` ends the session, and `kool_spin` exits with 0. With nothing playing, it doesn't ask. (test: "UI window: closing it ends the session")
- [x] `[auto]` **`kill -9` (the roadmap's exit criterion):** under `kool_spin --ui`, with a track playing on one deck and another paused, the real `ks-ui` is killed. The recording has no gap, by the 440 Hz rule of the engine-restart chaos test. A new `ks-ui` attaches, and its `showing deck` lines give both files, playing and paused, at the engine's positions. (test: "Chaos: killing the UI leaves no gap")
- [x] `[auto]` **A supervisor crash:** `kool_spin` is killed while a deck plays. The window stays, says so, and still pauses the deck. After a relaunch with `--ui --stop-previous`, the old `ks-ui` has exited and one new one is attached. After one without `--ui`, the old one is attached again. (test: "Chaos: the UI outlives the supervisor")

Everything else:

- [x] `[auto]` **The earlier steps' tests** all pass, with `opens_window.sh` given its own runtime directory.
- [x] `[auto]` **Every CI configuration** passes.
- [x] `[manual]` **By hand, on Linux and macOS,** in `release`, on the Inpulse 500: load and play two tracks from the window, and `kill -9` `ks-ui`. The music doesn't falter, and the window comes back with the right state. Passed on 2026-12-26, on Linux and macOS.
- [x] `[manual]` **A window out of sight isn't a hung one:** on Linux and macOS, with a track playing, the window is minimized, on another workspace, and behind a locked screen, for a minute each, and then the machine sleeps and wakes with every deck paused. `kool_spin.log` shows no killed UI. Passed on 2026-12-26, on Linux and macOS.
- [x] `[manual]` **To the front:** with the window behind others, `kool_spin --ui` brings it to the front on macOS. On GNOME with Wayland, from a launcher or a terminal, it comes to the front or GNOME shows a notification that brings it there; the result is noted here. (Reworded with the maintainer's approval on 2026-12-26: it required the front from a launcher, and in an X11 session, which is no longer checked.)
  - 2026-12-26: passes on macOS. On the Linux laptop (GNOME 46, Wayland), both from the launcher and from a terminal, GNOME shows "kool_spin is ready", and clicking it brings the window to the front. In a headless GNOME 46 session on the Linux desktop, the window came to the front by itself from the launcher; why the laptop differs isn't known.

## Out of scope

- Everything in ADR 0005 §5 and §6: the layout, the waveforms, and the playhead (steps 4 and 5). `host_time` and `output_latency` in `ks::client`'s snapshot come with step 4, which uses them.
- The library, and with it the second session of ADR 0005 §3, for library jobs (step 6).
- Choosing a file with a dialog, or by dropping it on the window: step 6's browser replaces the path field.
- The desktop entry on Linux and the app bundle on macOS, which come in step 9 (decision 4).
- Starting a UI on another display than the one `kool_spin` was started on: it has `kool_spin`'s environment.
- A window while the engine is still starting, or when it can't start: `kool_spin` reports that on standard error, as today.

## Open questions

None. The maintainer settled these on 2026-12-26:

1. **A launch whose window never opens** (requirement 8) ends `kool_spin` with status 1 if nothing is playing.
2. **Closing the window after a supervisor crash** (requirement 27) pauses the decks, and leaves a silent engine for the next launch to stop. Only `kool_spin` ever signals an engine.
3. **The activation token** (requirements 13 and 29) is passed on to the running window, on Wayland only. That takes no private Qt class, as this spec first said it would (changed with the maintainer's approval on 2026-12-26). Without it, starting kool_spin a second time from GNOME's launcher may only show a notification.
4. **The desktop entry and the app bundle** come in step 9 of ADR 0005 §11, because App Nap needs the bundle.
