# Feature: PipeWire by default, with real-time priority

- **Status:** Approved by the maintainer on 2026-12-23, including the changes it makes to two approved specs, and raising CI's real-time limit with `sudo`. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (step 1b of ADR 0005 §11)
- **Built by:** interactive

## Goal

On a stock Ubuntu, `kool_spin` plays through PipeWire with a real-time audio thread, and nothing has to be set up by hand. Where it can't get that priority, the health check says how to fix it.

## Context

- **Decisions that apply:** ADR 0005 §1 (PipeWire is the default) and §2 (real-time priority). ADR 0003 §15 (the output controller raises a device thread that isn't real-time).
- **What exists:** `--backend pipewire` in `ks-engine` and `ks-harness` (`specs/pipewire-backend/spec.md`). `system`, the default, is miniaudio's own order. The output controller reads a device thread's scheduling once, at its first callback, asks for `SCHED_FIFO` 70 if it isn't real-time, and keeps the answer until the device closes.
- **What we measured** on the Linux desktop on 2026-12-23 (PipeWire 1.0.5, `RLIMIT_RTPRIO` 0, not in the `pipewire` group), with `client-rt.conf`:
  - PipeWire's module asks rtkit from a thread of its own, so the priority arrives late: `SCHED_RR` 20, 2 to 5 ms after the context was created. Our single reading can come before it.
  - `pthread_getschedparam()` still said `SCHED_OTHER` 100 ms after the kernel had the thread at `SCHED_RR` 20.
  - Creating the context took 2 to 3 ms, D-Bus included. With no D-Bus at all, it still succeeded, without the priority.
  - The module lowers `RLIMIT_RTTIME` to 200 ms, soft and hard, for the whole process. A real-time thread that used the CPU for 200 ms without blocking was killed with `SIGKILL`, and the process with it. This answers ADR 0005 §2's question: the kernel ends a stuck audio thread before the supervisor's 500 ms heartbeat timeout does.
- **What we read** in PipeWire's source:
  - Where the user may use real-time priority (`RLIMIT_RTPRIO`), the module raises the thread itself, without D-Bus, and doesn't limit its running time.
  - 1.4 removed `client-rt.conf`: its `client.conf` loads the module, and asking for the old name logs a warning.
  - rtkit limits how often a user may ask, and may take the priority back from every thread it raised if one of them starves the machine.
- **A consequence of the 200 ms limit:** an engine that can't keep up at all, such as a `debug` build at 128 frames, may be killed and restarted, where it only glitched before.
- **This spec amends:**
  - `specs/pipewire-backend/spec.md` requirements 16 (`client.conf`) and 17 (`system` doesn't change).
  - `specs/health-checks/spec.md` requirements 5 and 6 (when the priority is read, and which thread counts) and 13 (the log line).

## Requirements

### The default

1. **`<ks/engine/system_backend.h>`,** in `ks::engine`, chooses what `system` means. On Linux it's PipeWire if it can be used, and otherwise miniaudio's `System`. Elsewhere it's miniaudio's `System`, as today. It has two functions, which list the devices and create the `DeviceSource`, and both choose by the same rule. The miniaudio backends to fall back on are a parameter, so that tests can use the null backend and never reach the machine's own audio.
2. **When it falls back:**
   - libpipewire can't be used, or there's no daemon to connect to (`NoBackend`); or
   - PipeWire has no sinks, as on a system where it only handles video and PulseAudio plays the sound.

   A daemon that's there but doesn't answer within 2 s is a failure, not a reason to fall back: what else would play then depends on the same daemon, or takes the sound card from it.
3. **Both functions say which backend they chose,** and why PipeWire wasn't used if it wasn't. `ks-engine` logs one warning: `PipeWire can't be used (<why>): playing through <backend>`. `ks-harness` prints the same line on standard error. Neither says anything when PipeWire is used, or on macOS.
4. **`--device <n>`** counts in the list of the backend that was chosen, which is what `ks-harness --list-devices` prints. A number that isn't in that list is a usage error, as today, and never a reason to fall back.
5. **The choice is made once,** when the source is created. A PipeWire that goes away later is a device loss, and the engine waits for it to return.
6. **`--backend system`** is the same as giving no `--backend`. `--backend pipewire` never falls back. The other names, and `ks-tone`, don't change. `--help` in `ks-engine` and `ks-harness` says what `system` means.

### Real-time priority

7. **PipeWire's real-time module is loaded:** the connection uses `client-rt.conf`, or `client.conf` from PipeWire 1.4 on. If the module can't raise the thread, playing carries on without, and the output controller asks as it does for any device.
8. **`read_scheduling()` reads the kernel's answer** on Linux, with `sched_getscheduler()` and `sched_getparam()` on the thread's kernel ID, so it never returns a value that glibc remembered. The control thread works the ID out from the `pthread_t`, through `pthread_getcpuclockid()`: asking for it on the audio thread would be a system call there, and glibc 2.39 has no direct way to convert one.
9. **The active device thread's priority is read again** at every health pass (once a second), from the kernel. A priority that arrives late counts from the next pass, and one that's taken away is reported. The output controller still asks for `SCHED_FIFO` 70 only once for each device it opens.
10. **While freewheeling, the real-time check is *unknown*.** Nothing can be heard then, and rtkit only raises PipeWire's thread, so on a stock Ubuntu every cable pull would otherwise warn of a problem that goes away with the device's return.

### Health

11. **The log line** for a thread that isn't real-time gains the fix, on Linux, when `RLIMIT_RTPRIO` is below 70:

    `health: the audio thread isn't real-time (other); RLIMIT_RTPRIO is 0, and 70 is needed. To fix it, run "sudo usermod -aG pipewire $USER", then log out and in again`

    `ks-play health` doesn't change: its line is for programs. The UI shows the fix in step 9 of ADR 0005.

### Tests and CI

12. **The private PipeWire hides the machine's D-Bus system bus too,** so that the tests don't use up the rtkit requests that the user's own programs need, and don't depend on whether the machine has rtkit.
13. **CI's Linux jobs raise the hard `RLIMIT_RTPRIO` to 95** and leave the soft one at 0 (`sudo prlimit`), so that the tests that need real-time priority run there, and no other test gets it. Today they skip themselves, "Health: real-time priority granted" among them.

### Documents

14. ADR 0003 §15 (when the priority is read, and freewheeling), ADR 0005 §2 (what step 1 found out about the 200 ms limit), the roadmap, the README, and `CLAUDE.md`'s status.

## Acceptance criteria

The tests are in `tests/acceptance/pipewire-default/`, and use step 1a's private PipeWire. Those marked *privileged* skip themselves where the hard `RLIMIT_RTPRIO` is below 95, and run in CI.

- [x] `[auto]` **PipeWire first:** with a private PipeWire and two sinks, `system` lists PipeWire's sinks and plays on the one asked for, with no warning; so does `kool_spin` without `--backend`. (test: "System backend: PipeWire comes first")
- [x] `[auto]` **Falling back:** with an unusable library, with no daemon, and with no sinks, listing and creating both use the fallback, the null backend here, and give the reason. (test: "System backend: falling back")
- [x] `[auto]` **Not falling back:** a daemon stopped by `SIGSTOP`, and a device number that isn't listed, are failures. (test: "System backend: failures that don't fall back")
- [ ] `[auto]` **macOS:** `system` is miniaudio's, with no reason given. (test: "System backend: elsewhere")
- [x] `[auto]` **PipeWire goes away later:** started through `system`, the engine freewheels when the daemon is killed, and plays again through PipeWire when it returns. (test: "System backend: PipeWire restarts")
- [x] `[auto]` **The module raises the thread** (*privileged*): with `RLIMIT_RTPRIO` 95, the audio thread is at the module's own priority, not at our 70. (test: "Real time: PipeWire's module raises the thread")
- [x] `[auto]` **The kernel's answer** (*privileged*): after a thread's priority is changed behind glibc's back, by system call, `read_scheduling()` returns the new one. (test: "Real time: reading the kernel's answer")
- [x] `[auto]` **Late, and taken away** (*privileged*): with a fake device whose thread is raised only after its first callback, the scheduling becomes real-time at the next reading; once it's lowered, it's reported as lost. (test: "Real time: a priority that comes late or goes")
- [x] `[auto]` **Freewheeling:** without a device, the real-time check is unknown, and nothing is logged about it. (test: "Health: real-time priority while freewheeling")
- [x] `[auto]` **The fix:** the log line has it when the limit is below 70, and only on Linux. (test: "Health: how to get real-time priority")
- [ ] `[auto]` **Every CI configuration:** all of the above pass in every preset, and the privileged tests ran, rather than being skipped, on Linux.
- [x] `[manual]` **Stock settings, on the Linux laptop with the Inpulse 500,** with a `release` build: `prlimit --rtprio=0 kool_spin -- --device <n>`, with no `pw-jack`, `pw-metadata`, or change to PipeWire's settings. `ks-play health` says `realtime=1 policy=rr priority=20`. 4 decks play for 10 minutes while `ks-library scan --full` and `analyze --all` run, with no late blocks.
  Checked by the maintainer on 2026-12-23: `realtime=1 policy=rr priority=20 rtprio_limit=0`. No late blocks in 1 minute of the 4 decks alone, a full scan of 3,079 files (35 s), and 10 minutes of analysis (339 tracks). The highest load sampled was 0.096, and the peak since `kool_spin` started was 0.441.
- [x] `[manual]` **Cable pull with the same settings:** nothing plays through the laptop's speakers, the music returns with the cable, `ks-play health` is back at `realtime=1`, and the log has no real-time warning.
  Checked by the maintainer on 2026-12-23: passed.
- [x] `[manual]` **No rtkit:** `DISABLE_RTKIT=1 prlimit --rtprio=0 kool_spin …` plays, and logs the warning with the fix.
  Checked by the maintainer on 2026-12-23: passed.

## Out of scope

- Choosing a device by name. A device number can mean another device after something is plugged in or out, or after the engine restarts with another backend, which takes an engine crash while PipeWire is down. Phase 3 lives with that until the settings can choose a device.
- Real-time priority for the freewheel thread on a stock system.
- A fix in the log for memory that isn't locked.
- Telling an engine that the kernel killed at the 200 ms limit from one that something else killed.

## Open questions

None.
