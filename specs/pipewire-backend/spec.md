# Feature: PipeWire backend

- **Status:** Approved by the maintainer on 2026-12-22; requirement 9's volume lock added, with the maintainer's approval, the same day. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (step 1a of ADR 0005 §11)
- **Built by:** interactive

## Goal

Play through PipeWire directly on Linux: choose a sink, play at the music's own sample rate, know the device's real latency, and notice when the sink goes and when it returns. In this step it's used only when asked for, with `--backend pipewire`. Step 1b makes it the default.

## Context

- **Decisions that apply:** ADR 0005 §1 (the backend) and §2 (real-time priority, which is step 1b). ADR 0003 §15 and `specs/device-loss/spec.md` (the output controller, which doesn't change here). `specs/miniaudio-devices/spec.md` requirement 18: engine output n is device output n.
- **What exists:** `AudioBackend` and `DeviceSource`, which this implements; `MiniaudioDeviceSource`, its model; and `ks-engine` and `ks-harness`, which each turn `--backend`, `--device`, `--rate`, `--channels`, and `--period` into a `MiniaudioSourceConfig`.
- **What a test program showed on the Inpulse 500** (Linux laptop, PipeWire 1.0.5, 2026-12-22), at 44.1 kHz with a period of 128:
  - The sink is `alsa_output.usb-Guillemot_Corporation_DJControl_Inpulse_500-00.analog-surround-40`: 4 channels, FL FR RL RR, and 44.1 kHz only.
  - Every callback asked for 128 frames, and PipeWire's graph ran at 44.1 kHz. The first callback came 8 ms after opening, and the longest gap between callbacks was 3.1 ms (a period is 2.9 ms).
  - Outputs 1 and 2 are the master output, and 3 and 4 the cue output (heard by the maintainer).
  - PipeWire reported a delay of 192 frames (4.4 ms).
  - Unplugging: within 4 ms the stream paused, the sink disappeared from the registry, and the stream failed with "target not found" and became unconnected. Music didn't move to another sink.
  - Plugging back in: the sink returned under the same `node.name` with another object ID, and played 9 ms after it appeared.
- **What a private PipeWire can test.** PipeWire and WirePlumber 0.4 run in a runtime directory of their own, with no D-Bus session, no device monitors, and a 4-channel null sink. They don't touch the machine's own audio. Checked on the Linux desktop: the test program played there at 44.1 kHz in 128-frame periods, and a recording of the sink's monitor had each output's beeps on that channel only. A null sink reports no delay, so latency is only checked on hardware.
- **WirePlumber's saved settings:** by default, it restores the volume and the target that a stream of the same name last had. `state.restore-props` and `state.restore-target`, set to false on the stream, are meant to turn that off, but WirePlumber 0.4 ignores them when a client sets them. It also saves volumes by role before name, so the volume of any `Music` player would be restored to ours. A saved target does no harm: the stream's own `target.object` comes first.

## Requirements

### Library

1. Everything is in `ks::engine`, in `<ks/engine/pipewire_backend.h>`, which has no PipeWire types and compiles on macOS. There, every function that needs PipeWire returns `NoBackend`.
2. **Loaded at run time.** The first use loads `libpipewire-0.3.so.0` with `dlopen`. If it's missing, lacks a function we need, or is older than 1.0, the result is `NoBackend`, with a message that says which. `ks-engine` doesn't link it. Building on Linux needs its headers (`libpipewire-0.3-dev`), and CMake says so if they're missing.

### Devices

3. **`list_pipewire_devices()`** returns PipeWire's sinks (`media.class` `Audio/Sink`), sorted by `node.name`, so that a device's number doesn't depend on the order in which devices were plugged in. Each `PipeWireDevice` has:
   - `node_name`, which identifies it;
   - `description`, for people, or `node_name` if the sink has none;
   - `positions`, its channels in order;
   - `rates`, as a list or a range, with its default;
   - `is_default`: whether it's the default sink in PipeWire's `default` metadata.

   It returns `NoBackend` if there's no daemon to connect to, and `OpenFailed` if the daemon doesn't answer within 2 s.

### The device source

4. **`PipeWireDeviceSource::create(config)`** returns a `DeviceSource`. `PipeWireSourceConfig` holds an optional `node_name`, and the channel count, sample rate, and period, each 0 for the default. It resolves the device as `MiniaudioDeviceSource` does: the name if one is given, whether or not a sink has it now; otherwise the default sink, or the first; and with neither, `OpenFailed`. It doesn't follow the default sink afterwards. `device()` returns the resolved device.
5. **One connection, watched.** The source keeps one connection and follows PipeWire's registry. `available()` says whether the sink is there and its format is known, from what the source has already been told: it never waits for PipeWire.
6. **Reconnecting.** If the connection ends, because PipeWire restarted, `available()` is false, and each later call starts a new connection if none is in progress. It's true again once the new daemon has the sink.
7. **`open(core, driver)`** returns `OpenFailed`, and opens nothing, if the sink isn't available. Otherwise it returns a backend, not started, in this format:
   - **Rate:** the configured one. Otherwise 44.1 kHz if the sink supports it, then 48 kHz, then the sink's default.
   - **Channels:** the sink's own count and positions. A smaller configured count takes the sink's first channels, and a larger one is `OpenFailed`. More than `kMaxOutputChannels` is `TooManyChannels`.
   - **Period:** the configured one, or 128 frames.
   - **After the first device has opened,** its rate and channel count are used from then on, as with miniaudio.
8. Backends don't depend on the source, and may outlive it.

### The stream

9. **Its properties.** It plays 32-bit float at the format above, and:
   - targets the sink by `node.name`, and never moves to another (`node.dont-reconnect`);
   - forces its rate on PipeWire's graph while it's open (`node.force-rate`);
   - asks for its period with `node.latency`, and renders whatever size PipeWire asks for;
   - isn't remixed (`stream.dont-remix`), and has the sink's own positions, so engine output n is device output n;
   - doesn't take a saved volume or target (`state.restore-props` and `state.restore-target` are false);
   - ignores any volume or mute set on it (`channelmix.lock-volumes`), saved or from the desktop's sound settings, so the engine's level always reaches the sink unchanged;
   - is named `kool_spin`, with the role `Music`.
10. **`info()`** gives the backend `"PipeWire"`, the device's description, and the rate, channels, and period asked for. `periods` and `output_latency` are 0, meaning unknown: the latency comes with each block.
11. **Each block's `output_latency`** is the time from its host time to its first frame leaving the device, by PipeWire's account: the time of PipeWire's last cycle, plus the delay it reports, plus what's already buffered in the stream, less the block's host time. It's 0 if PipeWire doesn't say, and is kept between 0 and 1 s.
12. **Stopping.** Once `stop()` returns, nothing renders until `start()` is called again. Neither is a loss.

### Loss

13. **`lost()`** becomes true, and stays true, when:
    - the stream fails, or becomes unconnected, other than through `stop()`;
    - its sink leaves the registry;
    - the connection to PipeWire ends.

    A stream that only pauses isn't lost: if its callbacks stop, the output controller's stall timeout (100 ms) decides.

### Real time

14. The process callback is `noexcept KS_NONBLOCKING`, and everything it uses is allocated before the stream starts. It calls PipeWire only to take a buffer, to queue it, and to read the time.
15. Those three functions are C functions in a library that clang can't check. They're called through pointers declared `KS_NONBLOCKING`, in one private header that says why. The maintainer approved this on 2026-12-22, for these three only. RealtimeSanitizer still checks what they do at run time, in the tests below under `rtsan`.
16. **Priority:** this step uses PipeWire's `client.conf`, which doesn't raise the audio thread. The output controller asks for real-time priority, as it does for miniaudio's thread. PipeWire's own module comes in step 1b.

### Programs

17. **`ks-engine` and `ks-harness` accept `--backend pipewire`,** and `--device <n>` then counts in `list_pipewire_devices()`'s order. `ks-harness --list-devices --backend pipewire` prints that list. `system` doesn't change. On macOS, `--backend pipewire` fails as `--backend alsa` does.
18. **CI:** the Linux jobs install `libpipewire-0.3-dev`, `pipewire`, and `wireplumber`.

## Acceptance criteria

The tests are in `tests/acceptance/pipewire-backend/`, and run on Linux unless a criterion says otherwise. Those that need PipeWire start the private one described above, with its configuration beside the tests, and never connect to the machine's own. They skip themselves, saying why, where `pipewire` or WirePlumber 0.4 isn't installed. CI sets `KS_REQUIRE_PIPEWIRE=1`, which makes that a failure.

- [x] `[auto]` **Listing:** with two null sinks, the list has both, in order of name, with their descriptions, positions, and rates, and marks the default one. The order is the same when they're created the other way round. (test: "PipeWire: listing the sinks")
- [x] `[auto]` **No PipeWire:** with no daemon, listing and creating a source return `NoBackend`. On macOS they always do. (test: "PipeWire: no daemon")
- [x] `[auto]` **Library versions:** a missing library, one without a function we need, and one older than 1.0 are each `NoBackend`, with a message naming the problem. (test: "PipeWire: a library we can't use")
- [x] `[auto]` **Resolving:** a given name, a name that no sink has, no name, and no sinks at all, as in requirement 4. (test: "PipeWire source: resolving the device")
- [x] `[auto]` **Choosing the format:** the rate and channels of requirement 7, for sinks that support 44.1 kHz, only 48 kHz, only 96 kHz, and a range; for smaller, larger, and too many channels; and for a second open. (test: "PipeWire source: choosing the format")
- [x] `[auto]` **Channel order:** with a different level on each of 4 outputs, a recording of the sink's monitor has each level on its own channel, unchanged to within 0.01 dB. The same holds for a sink whose channels are AUX0 to AUX3, after another `Music` player's volume was turned down, and when ours is turned down or muted. (test: "PipeWire: engine output n is device output n")
- [x] `[auto]` **The rate is forced:** with a daemon whose default rate is 48 kHz, playing at 44.1 kHz runs the graph at 44.1 kHz. (test: "PipeWire: the graph runs at our rate")
- [x] `[auto]` **Stopping isn't a loss:** started, stopped, and started again, it renders, then doesn't, then does, and is never `lost()`. (test: "PipeWire: stopping isn't a loss")
- [x] `[auto]` **The sink goes and returns:** through the output controller, removing the sink while another remains makes it freewheel, and nothing plays on the other sink. Creating the sink again makes it `Playing` again, in the same format. (test: "PipeWire: a sink that goes and returns")
- [x] `[auto]` **PipeWire restarts:** through the output controller, killing the daemon makes it freewheel. Starting a new one makes it `Playing` again. (test: "PipeWire: the daemon restarts")
- [x] `[auto]` **A daemon that hangs:** with the daemon stopped by `SIGSTOP`, `available()` still returns, listing fails with `OpenFailed`, and the output controller freewheels. After `SIGCONT` it's `Playing` again. (test: "PipeWire: a daemon that doesn't answer")
- [x] `[auto]` **The engine plays through it:** `kool_spin -- --backend pipewire --device <n>` plays on the private sink, and `ks-engine` isn't linked to `libpipewire`. (test: "PipeWire: ks-engine --backend pipewire")
- [ ] `[auto]` **Every CI configuration:** all of the above pass in every preset on Linux, and the backend builds and "PipeWire: no daemon" passes on macOS.
- [x] `[manual]` **Channels on the Inpulse 500** (Linux laptop): `ks-harness --backend pipewire` playing `channels.harness` plays only the low tone through the speakers, and only the high tone, in both ears, through the headphones. Nothing plays through the laptop's speakers.
  Checked by the maintainer on 2026-12-22, with a `release` build: right, with no late blocks and a peak load of 0.233. The audio thread had SCHED_FIFO priority 70. A `debug` build is too slow for this check: its peak load was 1.282, and it glitched.
- [x] `[manual]` **Latency on the Inpulse 500:** at 44.1 kHz and 128 frames, the blocks' `output_latency` stays between 3 and 10 ms while it plays.
  Checked by the maintainer on 2026-12-22, with a `release` build: 3.935 to 4.342 ms over 30 s, and 3.567 to 4.346 ms over the cable pull's 2 minutes.
- [x] `[manual]` **Cable pull on the Inpulse 500:** `ks-harness --backend pipewire` playing `cable-pull.harness`. Pulling the cable makes it freewheel within 1 s, with nothing from the laptop's speakers. Plugging it back in makes it play again within 2 s.
  Checked by the maintainer on 2026-12-22, with a `release` build: right, with no late blocks. It was `Playing` 11 ms after it started attaching.

## Out of scope

- PipeWire as the default on Linux, its real-time module, and the health check (step 1b).
- Following the default sink, or falling back to another one.
- Choosing a device by name on the command line.
- WirePlumber 0.5's configuration for the tests. The backend itself doesn't depend on WirePlumber's version.
- Stopping the user from moving our stream to another sink by hand in the desktop's sound settings, or from changing the sink's own volume.

## Open questions

None.

Amended by the maintainer on 2026-12-23, in step 1b (`specs/pipewire-default/spec.md` requirements 1 to 7): the connection uses the configuration that loads PipeWire's real-time module (requirement 16), and on Linux, `system` is PipeWire if it can be used (requirement 17).
