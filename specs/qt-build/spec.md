# Feature: Qt in the build

- **Status:** Approved by the maintainer on 2026-12-24, including Qt in `~/Qt` and `KS_BUILD_UI` on by default. Protected: build loops can't change it.
- **Roadmap:** Phase 3 (step 2 of ADR 0005 §11)
- **Built by:** interactive

## Goal

`cmake --workflow --preset debug` builds `ks-ui`, a Qt Quick program that opens an empty window, on Linux and macOS, on developers' machines and in CI, with the same checks as the rest of the code. The steps after this one then only add features.

## Context

- **Decisions that apply:** ADR 0005 §10 (Qt 6.12.1, aqtinstall, `KS_BUILD_UI`, the presets that build the UI, and tests without a screen). ADR 0001 (Qt isn't a vcpkg package). ADR 0002 (Qt is in the UI's process only).
- **What exists:** nothing with Qt. `kool_spin` knows nothing about `ks-ui` until step 3.
- **What we measured** on the Linux desktop on 2026-12-24, with aqtinstall 3.3.0, Qt 6.12.1, Clang 21, our presets, and a throwaway `ks-ui`:
  - **Installing:** 19 s for each platform. Unpacked, 1.6 GB on Linux and 1.5 GB on macOS, mostly static libraries for QML tools. Compressed, about 300 MB each. CI's caches hold 3.2 GB now, of the 10 GB that GitHub allows.
  - **Ubuntu packages:** Qt's CMake files refuse to configure without `libgl-dev`, and no other package was needed to build. Its X11 plugin needs `libxcb-cursor0` to run, and without it the program aborts. Its Wayland plugin needs nothing. The desktop has neither package.
  - **Warnings:** our flags, with warnings as errors, pass on Qt's headers and on the code that Qt generates. clang-tidy, as configured, found nothing to report in a class with `Q_OBJECT`, a property, a signal, and `QML_ELEMENT`.
  - **AddressSanitizer:** clean on the `offscreen` platform, leak detection included. On the real desktop, it reports leaks in GTK and fontconfig, which Qt's GNOME theme loads.
  - **QML's tools:** `qmllint` finds a name that doesn't exist, but exits with 0 unless it's told that no warning is allowed; a `.qmllint.ini` with `MaxWarnings=0` does that. It needs type information that the build generates, which took under a second from a fresh configure. At run time, the same mistake is only a line on standard error.
  - **The display:** Qt uses Wayland if it can find a session, even with `WAYLAND_DISPLAY` and `DISPLAY` unset. A test that doesn't ask for `offscreen` therefore opens windows on the developer's desktop.
  - **Graphics:** OpenGL on Wayland and on X11.
- **For step 4:** on `offscreen`, Qt Quick always uses its software renderer, whatever `QSG_RHI_BACKEND` says, and that renderer doesn't draw a `QQuickRhiItem`. Step 4's tests of the renderer need another way to draw into an image.
- **Not tried:** building on macOS. Qt's own files give macOS 14.4 as its minimum, and Xcode 16 to build.

## Requirements

### Installing Qt

1. **`tools/qt.sh [<folder>]`** installs Qt for the machine it runs on, Linux x86-64 or macOS, into `<folder>/<version>/`, with `<folder>` `~/Qt` by default, which is also where Qt's own installer puts it. CI runs the same script.
2. **What it installs:** `qtbase`, `qtdeclarative`, `qtshadertools`, and on Linux also `icu`, `qtsvg`, and `qtwayland`. Nothing else.
3. **Pinned:** the Qt version is in one file, `cmake/qt-version`, which the script, CMake, and CI's cache key all read. aqtinstall and everything it depends on are pinned with their hashes in `tools/qt-requirements.txt`, and installed with `--require-hashes` into a temporary virtual environment, which is deleted afterwards. aqtinstall checks Qt's archives against the checksums that Qt publishes.
4. **All or nothing:** the script installs into a temporary folder beside the final one, and renames it at the end, so an interrupted download never looks like an installed Qt. If that version is already there, it says so and changes nothing.
5. **It never uses `sudo`.** On Linux, if `libgl-dev` or `libxcb-cursor0` is missing, it ends by printing the `apt` command that installs them.

### The build

6. **`KS_BUILD_UI`,** a CMake option, builds everything that uses Qt. It's on by default, and off in the `tsan`, `rtsan`, and `fuzz` presets. With it off, CMake doesn't look for Qt.
7. **Finding Qt:** `KS_QT_ROOT`, a CMake variable or an environment variable, names the folder given to `tools/qt.sh`; its default is `~/Qt`. A Qt found through `CMAKE_PREFIX_PATH` is accepted too. The version must be at least the one in `cmake/qt-version`, with the same minor version.
8. **If Qt isn't found,** configuring fails with one message that gives both ways out: `tools/qt.sh`, and `-DKS_BUILD_UI=OFF`. If Qt is there but `libgl-dev` isn't, the message says that instead.
9. **Qt stays in the UI.** Only the UI's targets link to Qt or go through its code generators: `qt_standard_project_setup()` is never called for the whole project. No other program loads a Qt library.
10. **The targets:** `ks::ui` (`src/ui/`), a static library with the Qt classes and the QML, as the QML module `KoolSpin`; and `ks-ui` (`src/apps/ui/`), a thin `main.cpp`, built next to `kool_spin`. The QML is compiled into the program. `ks::ui_model` comes with the first code that belongs in it.

### `ks-ui`

11. **It opens one window,** titled `kool_spin`, 1280 by 800, dark, and empty. Closing it ends the program with 0.
12. **Its command line** has `--help`, besides Qt's own options, such as `-platform`. Anything else is a usage error, on standard error, with exit status 2.
13. **At the first frame** it writes one line on standard error, for tests and bug reports: `ks-ui: window open (Qt 6.12.1, wayland, OpenGL)`, with the version, platform, and graphics API in use.
14. **If the QML doesn't load,** it says so on standard error and exits with 1, rather than running without a window.
15. **It connects to nothing,** and `kool_spin` doesn't start it. That's step 3.

### Lint

16. **`tools/lint.sh` also checks QML,** in every tracked or new `.qml` file under `src/` and `tests/`: `qmlformat` for formatting, which `--fix` applies, and `qmllint`, in which any warning is a failure. Their settings are `.qmlformat.ini` and `.qmllint.ini`, at the top of the repository.
17. **The C++ checks don't change:** the UI's C++ code follows the existing `.clang-tidy`, with our own naming, `snake_case` for signals, slots, and properties included. Overrides of Qt's functions keep Qt's names.
18. **In a build without the UI,** `tools/lint.sh` says that it skipped the UI's code and the QML, and why.

### CI

19. **Qt is installed** in the jobs that build the UI, `debug`, `release`, and `asan` on both platforms, lint, and the macOS stress job, through an input of the setup action. It's cached, with a key made of the platform, `cmake/qt-version`, `tools/qt.sh`, and `tools/qt-requirements.txt`. The nightly BPM job builds `release` with `KS_BUILD_UI` off.
20. **Tests never open a window on a real display:** those that start Qt set the `offscreen` platform themselves, and don't rely on the caller's environment.

### Protected paths and documents

21. **Protected:** `tools/qt.sh`, `tools/qt-requirements.txt`, `.qmllint.ini`, and `.qmlformat.ini`. `cmake/qt-version` already is.
22. **Documents:** the README (installing Qt, the two Ubuntu packages, macOS 14.4), ADR 0005 §10 (what we measured, and the limit of `offscreen`), and `CLAUDE.md` (status, build instructions, and QML conventions).

## Acceptance criteria

The tests are in `tests/acceptance/qt-build/`. Those that need Qt are built only with `KS_BUILD_UI`.

- [x] `[auto]` **The window:** the main window loads offscreen, with its title and size, is visible, and is drawn in its background colour. (test: "UI: the main window")
- [x] `[auto]` **QML that doesn't load:** loading a type that doesn't exist is a failure with a reason. (test: "UI: QML that doesn't load")
- [x] `[auto]` **The program:** `ks-ui` writes its one line with the version and `offscreen`, and keeps running until it's stopped. (test: "ks-ui: opens its window")
- [x] `[auto]` **Its command line:** `--help` exits with 0, and an unknown argument with 2 and a message. (tests: `ks-ui.help`, `ks-ui.rejects_unknown_arguments`)
- [x] `[auto]` **Closing the window** ends the program with 0. (test: "UI: closing the window ends the program")
- [x] `[auto]` **Qt stays in the UI:** none of `kool_spin`, `ks-engine`, `ks-worker`, `ks-play`, and `ks-library` lists a Qt library among the libraries it loads, and `ks-ui` does. (test: `programs.only_ks_ui_uses_qt`)
- [x] `[auto]` **Without Qt:** configuring against an empty `KS_QT_ROOT` fails with the message of requirement 8, and succeeds with `KS_BUILD_UI` off. (tests: `configure.without_qt`, `configure.without_the_ui`)
- [x] `[auto]` **QML lint works:** with our settings, `qmllint` fails on a file that uses an unknown name, and passes on the same file without it. (test: `guardrail.qml_lint_fails_on_a_warning`)
- [ ] `[auto]` **Every CI configuration** passes, with the UI built in `debug`, `release`, and `asan` on Linux and macOS.
- [ ] `[manual]` **Linux:** after `tools/qt.sh` on a machine without Qt, the `debug` workflow passes, and `ks-ui` opens its window on Wayland and in an X11 session (or with `-platform xcb`).
- [ ] `[manual]` **macOS:** the same on the MacBook, with the `debug` and `asan` workflows. `ks-ui` reports `cocoa` and `Metal`.

## Out of scope

- Starting `ks-ui` from `kool_spin`, connecting to it, logs, and signals (step 3).
- Anything in the window (steps 3 to 6), and shaders in the build, beyond installing Qt's shader tools (step 4).
- The desktop entry, the app bundle and its icon, and copying Qt's libraries into a package.
- clazy, a second linter for Qt's C++ code: clang-tidy already runs, and it's one more tool to pin.
- Qt on Linux arm64.

## Open questions

None.
