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
- macOS: Xcode command-line tools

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

`tools/lint.sh` checks formatting and runs clang-tidy.

To check audio output, play a short test tone at -20 dBFS:

```sh
build/debug/src/apps/tone/ks-tone                    # first backend that works
build/debug/src/apps/tone/ks-tone --backend alsa     # or pulseaudio, jack, coreaudio
```

## Audio on Linux

kool_spin plays through PipeWire (1.0 or later), and needs no setup on a stock Ubuntu: PipeWire gets the audio thread real-time priority through rtkit. If PipeWire can't be used, it plays through PulseAudio, ALSA, or JACK, and the log says why.

If the log says that the audio thread isn't real-time, run `sudo usermod -aG pipewire $USER`, then log out and in again.

## License

GPL-3.0-or-later. See [LICENSE](LICENSE).
