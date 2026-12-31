# kool_spin

[![CI](https://github.com/koolspin/kool_spin/actions/workflows/ci.yml/badge.svg)](https://github.com/koolspin/kool_spin/actions/workflows/ci.yml)

DJ Software - 30 years later.

An open-source DJ application for Linux and macOS, designed so the music keeps playing no matter what fails. It's in early development; see the [roadmap](docs/roadmap.md) and the [design decisions](docs/adr/).

## Building

Requirements:

- CMake 3.28 or later, and Ninja
- [vcpkg](https://github.com/microsoft/vcpkg), with `VCPKG_ROOT` pointing at it
- Linux: Clang 21 (`sudo tools/llvm.sh 21 all` on Ubuntu and Debian)
- Linux on x86-64: NASM, which FFmpeg's build needs (`sudo apt install nasm`)
- Linux: PipeWire's headers (`sudo apt install libpipewire-0.3-dev`)
- macOS: macOS 14.4 or later, and Xcode 16 or later's command-line tools
- Qt 6.12, for the desktop UI: `tools/qt.sh` installs it in `~/Qt` (1.6 GB), without changing the system. It needs a Python from 3.9 to 3.14, which Xcode's command-line tools include
- Linux: three packages that Qt needs (`sudo apt install libgl-dev libxcb-cursor0 libxkbcommon-dev`)
- Linux, optional: Xvfb (`sudo apt install xvfb`). The tests that draw the waveforms use it, and skip themselves without it

To keep Qt in another folder, run `tools/qt.sh <folder>` and set `KS_QT_ROOT=<folder>` in the environment. To build without the UI, and without Qt, configure with `-DKS_BUILD_UI=OFF`.

Configure, build, and run the tests in one step:

```sh
cmake --workflow --preset debug
```

| Preset | Purpose |
|---|---|
| `debug` | Day-to-day development |
| `release` | Optimized, with debug info for crash reports |
| `asan` | AddressSanitizer and UndefinedBehaviorSanitizer |
| `tsan` | ThreadSanitizer |
| `rtsan` | RealtimeSanitizer (Linux only) |
| `fuzz` | libFuzzer instrumentation (Linux only) |

`debug`, `release`, and `asan` build the UI, `ks-ui`. The others don't, and don't need Qt.

`tools/lint.sh` checks the formatting of the C++ and QML code, and runs clang-tidy and qmllint.

To check audio output, play a short test tone at -20 dBFS:

```sh
build/debug/src/apps/tone/ks-tone                    # first backend that works
build/debug/src/apps/tone/ks-tone --backend alsa     # or pulseaudio, jack, coreaudio
```

## Running

```sh
build/release/bin/kool_spin --ui
```

This starts the engine and opens the window, which shows 2 or 4 decks, each with its waveform, overview, transport, and tempo, and the mixer between them. For now, a track is loaded by its path. If the window crashes, the music plays on and a new window opens. Closing the window ends the session. While a session is running, the same command brings its window to the front.

Without `--ui`, kool_spin runs without a window, and `ks-play` controls it from the command line.

## Audio on Linux

kool_spin plays through PipeWire (1.0 or later), and needs no setup on a stock Ubuntu: PipeWire gets the audio thread real-time priority through rtkit. If PipeWire can't be used, it plays through PulseAudio, ALSA, or JACK, and the log says why.

If the log says that the audio thread isn't real-time, run `sudo usermod -aG pipewire $USER`, then log out and in again.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
