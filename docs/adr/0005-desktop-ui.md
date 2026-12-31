# ADR 0005: Desktop UI, and audio on Linux

- **Status:** Accepted
- **Date:** 2026-12-22

## Context

Phase 3 of the [roadmap](../roadmap.md) builds the desktop UI: the decks with their scrolling waveforms, the library browser, and settings. It starts with the Linux audio setup, because Phase 2's full-load check needed four things done by hand before the engine played properly on the Linux laptop.

The earlier ADRs settle part of it:

- [ADR 0001](0001-tech-stack.md) chose Qt 6.8 or later with Qt Quick, waveforms drawn as a `QQuickRhiItem`, and JACK through PipeWire for audio on Linux.
- [ADR 0002](0002-reliability-and-process-model.md) puts the UI in its own process, `ks-ui`, which hosts the library and which the supervisor restarts. App Nap, Low Power Mode, and display sleep on Linux wait for it.
- [ADR 0003](0003-engine-threading-ipc-and-memory.md) makes the supervisor the hub, gives each client a command ring, and publishes each deck's position with the host time at which it's heard. It rules out rtkit in the engine.
- [ADR 0004](0004-library-and-analysis.md) keeps the library in `ks::library`, without Qt, for `ks-ui` to host.

That leaves open:

- how the engine reaches the sound card on Linux, and gets real-time priority there;
- who starts the UI, what happens when it crashes, hangs, or is closed, and how it learns what's loaded;
- the screen's layout;
- how the waveform is drawn, and what keeps it in time with the sound;
- how the UI shares the library with `ks-library`;
- where settings and tempo corrections are kept;
- the Qt version, and how code that uses Qt is built and tested.

### What we found about audio on Linux

- **miniaudio's JACK backend has no devices.** It lists one "default" device, and connects its outputs to every physical playback port, in `ma_device_start__jack()`, with no option to stop it (read in the version we use).
- **Ubuntu 24.04 doesn't install PipeWire's JACK library** by default. The Linux desktop doesn't have it.
- **PipeWire's own API does what we need.** On 2026-12-22, a test client linked to libpipewire 1.0.5 played silence through a stereo USB device on the Linux desktop, with PipeWire's stock settings (48 kHz the only allowed rate) and no real-time permissions for the user:

| Asked for | Got |
|---|---|
| One sink, by name (`target.object`) | That sink only |
| A sink that doesn't exist, with `node.dont-reconnect` | An error, "target not found", and no other sink |
| 128 frames at 48 kHz (`node.latency`) | Callbacks of 128 frames |
| 44.1 kHz (`node.rate`) | The graph stayed at 48 kHz, and PipeWire resampled |
| 44.1 kHz (`node.force-rate`) | The graph ran at 44.1 kHz |
| The device's delay (`pw_stream_get_time_n()`) | 187 to 192 frames |
| Real-time priority, with `client.conf` | None |
| Real-time priority, with `client-rt.conf` | `SCHED_RR`, priority 20, through rtkit |

  It wasn't tried on the Inpulse 500, which has 4 channels. Step 1 does that before anything is built on it.

Constraints:

- The exit criteria: `kill -9` on the UI causes no audio interruption, and the restarted UI shows the correct state; 4 decks' waveforms at the display's refresh rate on a laptop; a playhead that shows what's audible.
- The engine never waits on another process, and the music never depends on the UI.
- AI agents write most of the code. When two designs are otherwise equal, we take the one that the compiler, the sanitizers, the fuzzers, and the tests can check.

## Decision

### 1. Audio on Linux: a native PipeWire backend

- **Our own backend** on libpipewire's `pw_stream`, behind `AudioBackend` and `DeviceSource`, beside the miniaudio one. The output controller, device loss, and the render core don't change.
- **Loaded at run time** (`dlopen` of `libpipewire-0.3.so.0`, 1.0 or later), as miniaudio loads its backends, so the engine still starts on a system without PipeWire. Building on Linux needs the headers, from Ubuntu's `libpipewire-0.3-dev`.
- **The default.** On Linux, `--backend system` tries PipeWire first, and then miniaudio's order, with a warning in the log that says which one it used. It moves on if PipeWire can't be used or has no sinks, but not if its daemon doesn't answer: what would play then depends on the same daemon, or takes the sound card from it. `--backend pipewire` names it. macOS stays with miniaudio and Core Audio.
- **The device** is a sink, identified by its `node.name`, which is the same after it's unplugged and plugged back in to the same port. The stream asks for that sink only and never moves to another, so an unplugged device is a loss (ADR 0003 §15), not music from the laptop's speakers.
- **Channels:** the stream takes the sink's own channel positions, in the sink's order, so engine output n is device output n, as `specs/miniaudio-devices/spec.md` requires.
- **The rate:** `--rate` if it's given. Otherwise 44.1 kHz if the device supports it, since most music is at that rate, and then 48 kHz, and then the device's own default. The stream forces the rate on PipeWire's graph while it's open. Other applications that play at the same time are resampled, not us.
- **The period:** `--period`, or 128 frames, as `node.latency`. PipeWire may still call back with another size, and the engine renders any size (ADR 0003 §3).
- **Latency:** each block's `output_latency` comes from the delay that PipeWire reports for the device, not from an estimate based on the buffer's size.
- **PipeWire itself restarting** ends the stream. That's a device loss like any other: the decks keep running, and the source polls until it can reconnect.

### 2. Real-time priority on Linux

- **PipeWire's real-time module** (`libpipewire-module-rt`, which `client-rt.conf` loads, and `client.conf` from PipeWire 1.4 on) raises the audio thread. Where the user has permission, through the `pipewire` group, it raises the thread directly, to a higher priority. Otherwise it asks rtkit.
- **This amends ADR 0003 §15,** which ruled out rtkit because it brings D-Bus into the engine. PipeWire's library makes the call, once, as the stream starts, and not on the audio thread; our code never uses D-Bus. The risk is libdbus's code in the engine's process. The gain is an engine that has real-time priority on a stock Ubuntu.
- **rtkit's limit:** it only raises a thread in a process that limits how long a real-time thread may run without blocking (`RLIMIT_RTTIME`). An audio thread stuck in a loop would be ended by the kernel before the heartbeat timeout, and the supervisor restarts the engine either way. Step 1b checked this: the module sets the limit to 200 ms for the whole process, and a real-time thread that ran that long without blocking was killed with `SIGKILL`, and its process with it. So an engine that can't keep up at all, such as a `debug` build at 128 frames, may be restarted, where it only glitched before. Where the user has permission, the module sets no limit.
- **The health check reads the kernel's answer.** `read_scheduling()` uses `pthread_getschedparam()`, which in glibc remembers its first answer, so it can miss a priority that rtkit sets later. On Linux it uses the thread's ID with `sched_getscheduler()` instead. It has to: rtkit's answer comes a few milliseconds after the stream's thread starts, and glibc still gave the old one 100 ms later.
- **If it still fails,** the health check says how to fix it: join the `pipewire` group, and log in again.

### 3. The UI process

- **Started by the supervisor.** `kool_spin --ui` starts `ks-ui` once the engine is ready. Without `--ui`, `kool_spin` runs as it does today, for scripts, tests, and headless use. The desktop entry on Linux and the app bundle on macOS pass `--ui`.
- **A client like any other.** `ks-ui` connects to the supervisor's socket through `ks::client`, not through an inherited one (amends ADR 0003 §6), so a developer can also start it by hand, under a debugger. It opens two sessions: one with a command ring, for the decks, and one for library jobs, so that a long scan never delays a load.
- **If it crashes,** the supervisor starts it again. After three crashes in 30 seconds it stops trying: the music plays on, and `ks-play` still works. If no window has ever opened and no deck is playing, `kool_spin` exits instead, so that a launch from the desktop doesn't leave a program that nobody can see.
- **If it hangs,** the supervisor kills it and starts it again. It pings the UI, whose main thread answers, and allows 10 seconds, not counting time in which the supervisor didn't run either, such as while the machine sleeps. A UI that was started by hand is never pinged, killed, or restarted.
- **Running `kool_spin --ui` again** while a session is running asks the running supervisor for its UI: it starts one if there's none, and otherwise brings the window to the front. That's also the way back after the supervisor has given up.
- **Closing the window ends the session,** after asking for confirmation if a deck is playing. The UI sends `Stop`, and the engine fades out.
- **If the supervisor crashes,** the UI stays, and keeps control through its ring (ADR 0003 §12). It says that tracks can't be loaded, and that `kool_spin` has to be started again, which stops the music. It keeps trying to connect. A new supervisor accepts one UI: its own, if it was started with `--ui`, and the old one then exits; otherwise the old one, which carries on. Closing the window without a supervisor pauses the decks, and leaves the engine for the next launch to stop.

### 4. What the UI knows

- **The engine's state is the truth.** The UI shows what the engine publishes, never what it last asked for. A control follows the user's hand while it's being dragged, and the engine's state otherwise. A UI that restarts, or a second client that moves a fader, therefore needs no special case.
- **What's loaded.** The engine's state holds each deck's track ID, but not the file. A new request asks the supervisor, which already keeps this for the journal, for each deck's track ID and path; it sends the same message to clients that asked whenever a deck changes. The UI finds the file in its library by its path.
- **Timing.** `ks::client`'s snapshot gains each deck's `host_time` and `output_latency`, which the engine already publishes and the snapshot leaves out.
- **Threads.** The main thread never does I/O, waits for an answer, or queries the database. The sessions, the database's reads, and its writes each have a thread, and pass results to the main thread as Qt queued calls. The main thread reads the engine's state itself, once per displayed frame: that's a copy from shared memory, without a system call. If a block doesn't read cleanly at the first try, it keeps the last frame's copy.

### 5. The layout

Horizontal, stacked waveforms: one row for each deck, across the full width, at the top. The music moves from right to left under one playhead line in the centre that all the decks share. Below are the deck panels, and then the library.

```
┌────────────────────────────────────────────────────────────────────────────┐
│ kool_spin      MAIN ▮▮▮▮▮▯▯   audio OK · 44.1 kHz · 128      [2|4 decks]  ⚙│
├──────────────────────────────────────▼─────────────────────────────────────┤
│ 1 126.0  ┊▁▁▁█▇▅▃▂▁▁▂▅▃┊▁▁▁█▇▅▃▂▁▁▂▅▃┃▁▁▁█▇▅▃▂▁▁▂▅▃┊▁▁▁█▇▅▃▂▁▁▂▅▃┊▁▁▁█▇▅▃▂ │
│ 2 126.0  ┊▁▂▁▇█▆▃▂▂▁▁▄▃┊▁▂▁▇█▆▃▂▂▁▁▄▃┃▁▂▁▇█▆▃▂▂▁▁▄▃┊▁▂▁▇█▆▃▂▂▁▁▄▃┊▁▂▁▇█▆▃▂ │
├──────────────────────────────────────┬─────────────────────────────────────┤
│ 1  Title                    126.0 BPM│ 2  Title                   126.0 BPM│
│    Artist            -3:12  +0.0 %   │    Artist           -5:40  +1.2 %   │
│ [▁▃▅▇▇▅▂│▂▅▇▇▇▅▃▂▁▁▂▅▇▇▅▃▂▁]         │ [▁▁▂│▅▇▇▆▅▂▂▃▅▇▇▇▅▃▂▁▂▅▇▅▃▁]        │
│ (CUE) (PLAY)   half dbl  <grid>      │ (CUE) (PLAY)   half dbl  <grid>     │
├──────────────────────────────────────┴─────────────────────────────────────┤
│ Search: daft_                                                12 of 48,210  │
│ Title              Artist              BPM     Length   Folder             │
│ ...                                                                        │
└────────────────────────────────────────────────────────────────────────────┘
```

- **Time, not track frames,** is the horizontal scale: a deck playing 2% faster is drawn 2% narrower. Two decks in time therefore show their grid lines at the same places, across all the rows.
- **2 decks by default, or 4,** which adds two rows and makes the panels a block of 2 by 2.
- **Mixer controls:** each panel also has its channel's fader and headphone cue button, with the crossfader between the panels (not in the drawing). The engine has had these since Phase 1, and without them on screen, mixing would need `ks-play` until controllers arrive in Phase 4.
- **Added in step 5** (`specs/deck-views/spec.md`): each panel also has a tempo slider, nudge buttons, a trim, and its channel's side of the crossfader, and the strip between the panels has the main and headphone levels and the cue mix. The main level meter in the drawing came after it, in a step of its own (`specs/level-meter/spec.md`): two bars, left and right, in the middle of the header, and a light for the limiter. The engine measures and publishes the levels.
- **The keyboard** controls play, cue, search, and loading.

### 6. The waveform

- **One item draws every row:** a single `QQuickRhiItem` for the whole waveform area, so all the rows are drawn from the same moment.
- **The data** is the 3-band summary from the track's cache file (ADR 0004 §6), checked by `read_cache_file()`. Until the library is in the UI (step 6), it comes from an analysis job for each loaded track instead, on a second session with the supervisor, and nothing is stored (`specs/waveforms/spec.md`). It's uploaded once per track as a texture, with smaller copies that keep each group's peaks, for zooming out. Moving the waveform changes only a few numbers per frame. The shader's work depends on the pixels, not on the track's length.
- **No compute shaders,** so it runs on Metal, Vulkan, and OpenGL alike. Qt chooses the graphics API.
- **A track without an analysis** shows an empty row with its position, and the UI asks for its analysis next, before anything else it wants analyzed. While analyzing the library, it has only a few jobs waiting at the supervisor at once, so that a loaded track's turn comes soon. A 6-minute track took 1.7 s on the Linux desktop.
- **The playhead shows what's audible:**
  - The engine publishes that track frame `position` is due at the driver at `host_time`, and is heard `output_latency` later.
  - For a frame that will be displayed at time `t`, the playing deck is therefore drawn at `position + rate × track_sample_rate × (t − host_time − output_latency)`.
  - `t` is the frame's expected time on the screen: the time at which it's drawn, plus the display's delay, estimated in refresh intervals.
  - That position is smoothed, with a time constant of 150 ms, because the times on both sides are uneven by a few milliseconds. A distance of more than 30 ms, as after a seek, is jumped.
  - The deck isn't moved more than 250 ms from its last published position, so the waveform of a dead engine stops instead of running on. A paused deck isn't moved at all.
- **The arithmetic is separate from the drawing.** The position, the visible range, and the grid lines come from functions without Qt, which every preset tests.
- **Measured:** the error between sound and picture is filmed with a phone's slow-motion camera, playing a click track, on the laptop and the Mac. If Core Audio's part of it is too large, a native Core Audio backend follows, as ADR 0003 §3 says.

### 7. The library in the UI

- **`ks-ui` holds the library's writer lock while it runs.** `ks-library search` still works beside it. `ks-library scan` and `analyze` are refused, and name the process that holds the lock, as today.
- **Scans and analysis** run in the UI, on `ks::library`'s own functions, which gain a way to report progress and to be stopped.
- **Browsing:** the list loads rows as it's scrolled, each page starting after the last row of the one before, along the index that search uses. An empty search shows the whole library. A new letter in the search field abandons the query before it.
- **Watching folders:** inotify on Linux and FSEvents on macOS only say which folders to scan. The scanner still decides what changed, so a missed notification costs a delay, never a wrong library. If inotify's limit is reached, the UI says so, and the folders without a watch are scanned when it starts. New files are scanned, and analyzed once no deck is playing.

### 8. Settings and corrections

- **Settings** are in `library.db`, in a table of names and values, so they're backed up with it. Each is checked when it's read, and an invalid one is replaced by its default. The first is the BPM range.
- **A tempo correction belongs to the track** (its audio), so every copy of the file has it, and a rescan or a new analyzer version keeps it. It's stored apart from the analysis, which stays as found:
  - the tempo: a factor (half or double) or a value that the user entered, which is shown as it is, whatever the range;
  - the grid's shift: half a beat, or none.
- **One function** turns an analysis, a range, and a correction into the grid that's shown. The UI and `ks-library` both use it.

### 9. Health and the machine

- **Before playing,** the UI shows the health checks that fail, with what to do about each one. The status line at the top shows them from then on. They never block playing.
- **On macOS,** the UI process opts out of App Nap while a deck is loaded, and reads Low Power Mode, through a small Objective-C++ file.
- **On Linux,** it blocks display sleep while a deck is loaded, through the desktop's D-Bus interface, with Qt's D-Bus module. That's in the UI process, never in the engine.

### 10. Qt: version, build, and tests

- **Qt 6.12,** pinned to 6.12.1 in CI. It's the current LTS release, supported until 2031-09-30. Qt 6.8's patches are now for commercial customers only. The renderer uses the `QRhi` classes, which Qt doesn't promise to keep compatible between minor versions, so changing the minor version is a decision, not an update.
- **Installed with aqtinstall,** at a pinned version, in CI and by developers, by `tools/qt.sh`: Qt's base, declarative, and shader tools modules, and on Linux also its Wayland and SVG modules and ICU. It takes about 20 s, and 1.6 GB on the disk (300 MB in CI's cache). Qt is under the LGPL or GPL, both compatible with our licence.
- **On Ubuntu,** Qt's CMake files need `libgl-dev`, its private headers, which have the `QRhi` classes, need `libxkbcommon-dev`, and its X11 plugin needs `libxcb-cursor0`. A system without a desktop, such as CI's runner, also needs `libegl1` and `libfontconfig1`. **On macOS,** Qt needs 14.4 or later, and Xcode 16 to build.
- **Two libraries and a thin `main.cpp`:** `ks::ui_model` has no Qt (the playhead, the grid, what's loaded, and the settings), and `ks::ui` has the Qt classes and the QML.
- **What each preset builds:** an option, `KS_BUILD_UI`, builds `ks::ui` and `ks-ui`. It's on in `debug`, `release`, and `asan`, and off in `tsan`, `rtsan`, and `fuzz`: Qt's binaries aren't instrumented, and `tsan` would report races that aren't there. `ks::ui_model` is built and tested in all of them.
- **Tests** run without a screen, on Qt's `offscreen` platform. They check models and QML behaviour, and the process tests kill a real `ks-ui`. The renderer is drawn into an image with a software driver, and checked at chosen points, not compared pixel by pixel. On `offscreen`, Qt Quick uses its own software renderer, which doesn't draw a `QQuickRhiItem`, unless it has an X server and `QT_QUICK_BACKEND=rhi` is set. So on Linux, the tests that draw start a private `Xvfb`, with Mesa's software driver, and skip themselves where it isn't installed (`KS_REQUIRE_XVFB=1`, which CI sets, makes that a failure). On macOS, the renderer's tests draw with Metal. Frame rate is measured in the hardware tier (`docs/process.md`).
- **AddressSanitizer** is clean on `offscreen`, leak detection included. On a real GNOME desktop it reports leaks in GTK and fontconfig, which Qt's theme loads.
- **Real time:** nothing in the UI is real-time code. Its commands go into its ring, as `ks-play`'s do.

### 11. The steps

One pull request each. A step built by a loop gets its spec and acceptance tests interactively first (`docs/process.md`).

0. **This ADR,** with its amendments to ADRs 0001 to 0003, the roadmap, and `CLAUDE.md`. Interactive.
1. **Audio on Linux,** in two parts. Interactive.
   - **1a, the backend:** devices, playing, latency, and loss. Its first check is the Inpulse 500's 4 channels, and its last a cable pull.
   - **1b, by default:** PipeWire as the default, real-time priority, and the health check. Closes the roadmap's Linux audio items.
2. **Qt in the build:** aqtinstall in CI on both platforms, `KS_BUILD_UI`, lint for Qt code, and a `ks-ui` that opens an empty window. Interactive.
3. **The UI process:** `--ui`, restarting, the hang check, closing, what's loaded on each deck, and a plain window with the decks' state as text, and load, play, and pause. Interactive. Closes: `kill -9` on the UI.
4. **The waveforms:** the playhead, the renderer, and the grid lines. Interactive. Closes: the display's refresh rate with 4 decks, and the latency-compensated playhead.
5. **The deck views:** the panels, overview, transport, mixer controls, and keyboard. Loop. Then, as a small step of its own, **the main level meter.** Interactive.
6. **The library in the UI:** the browser and search, loading, folders, and scans and analysis with progress. Loop.
7. **Settings and corrections:** the schema, the BPM range, a track's tempo, and the half-beat shift. Loop. It needs step 6.
8. **Watching folders.** Interactive, since a loop can't build the macOS half. It needs step 6.
9. **Health and the machine:** the health view, App Nap, Low Power Mode, display sleep, and the desktop entry and app bundle, which App Nap needs. Interactive, for the same reason.
10. **Closeout:** the maintainer plays a set on the Inpulse 500 with the UI on Linux and macOS, during which the UI is killed.

## Consequences

- **The engine has a second audio path** on Linux, about which we have to know more than miniaudio asked of us. In return, users set nothing up, and the playhead has a measured latency.
- **CI can't play through PipeWire** without a daemon. Step 1a's spec decides how much a private daemon with a null sink can test. The rest is checked on hardware.
- **libdbus is loaded in the engine** on Linux. It stays loaded once PipeWire has loaded it: unloading it with each connection leaked about 700 bytes.
- **The supervisor grows again:** a third kind of child, and two or three new messages. It stays single-threaded and links only the standard library.
- **`ks-library` can't scan or analyze while the UI is open.**
- **CI gets slower:** it installs Qt in the jobs that build the UI, and builds it.
- **`tsan` doesn't check the Qt code,** so its threads only pass values through queued calls, and everything with logic of its own belongs in `ks::ui_model`.

## Out of scope

- Choosing the audio device in the settings. `kool_spin --ui -- --device <n>` chooses it in this phase, and otherwise the system's default device is used.
- Packages and installers, beyond the desktop entry and a local app bundle.
- Crates and playlists, editing tags, and cover art.
- Hot cues, loops, sync, and key lock (roadmap, **Later**).

## Alternatives considered

- **miniaudio's JACK backend, disconnecting the other ports afterwards:** they would be connected for a moment at every start, so main and cue could be heard from the laptop's speakers.
- **Our own JACK client:** also works with a real JACK server. But users would have to install PipeWire's JACK library, and we'd have to find it, since it isn't on the default library path.
- **ALSA `hw:` by default:** exact rates and periods, but no other application can use the device, and PipeWire has to release it first. It stays available with `--backend alsa`.
- **Linking libpipewire:** the engine wouldn't start on a system without it.
- **No rtkit, and instructions instead:** every new user on Ubuntu would start without real-time priority.
- **A helper process that asks rtkit:** keeps D-Bus out of the engine, but adds a process for one call that PipeWire's module already makes.
- **The UI starting `kool_spin`:** closing or crashing the UI would then be tied to the process that has to outlive it.
- **`ks-ui` taking the library's lock only while it writes:** `ks-library scan` could run beside it, but two processes would scan the same folders, and the UI wouldn't see the other's changes.
- **Vertical waveforms, or one in each deck panel:** the first leaves too little width with 4 decks and the library, and in the second, beats on different decks are harder to compare by eye. The maintainer chose the horizontal, stacked layout on 2026-12-22.
- **One waveform item per deck:** simpler, but Qt may draw them from different moments.
- **Qt 6.8:** its open-source releases have ended.
- **Qt 6.4 from Ubuntu's packages:** has no `QQuickRhiItem`, which arrived in 6.7.
- **Building Qt with sanitizers:** `tsan` could then check the UI, but it means building Qt ourselves for every preset.
- **Settings in `QSettings`:** a second store, outside the backups, which `ks-library` couldn't read.
