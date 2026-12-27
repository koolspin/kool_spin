// SPDX-License-Identifier: GPL-3.0-or-later
// Which file a track's waveform is of, when the path alone doesn't say
// (specs/waveforms/spec.md requirements 6, 8, and 9). The rest is in
// tests/acceptance/waveforms/window_waveform_test.cpp.

#include "fake_kool_spin.h"
#include "ui_support.h"
#include "window_support.h"
#include "xvfb_support.h"
#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace {

using ks::processes::test::Milliseconds;
using ks::ui_process::test::Files;
using ks::ui_process::test::Window;
using ks::waveforms::test::Environment;
using ks::waveforms::test::FakeKoolSpin;

void write(const std::filesystem::path& path, std::string_view text) {
    std::ofstream{path, std::ios::trunc} << text;
}

} // namespace

TEST_CASE("Analyses: a path that leads to another file", "[ui]") {
    Environment environment;
    environment.set("QT_QPA_PLATFORM", "offscreen");
    const Files files;
    const std::filesystem::path path = files.path() / "a.wav";
    write(path, "one");
    FakeKoolSpin kool_spin;
    Window window{kool_spin.dir()};
    kool_spin.attach(window);
    kool_spin.put(0, {.id = 1, .path = path});
    kool_spin.found(kool_spin.asked(window, path), 126.0);
    CHECK(window.says("deck1Tempo", "126.0"));

    SECTION("the file was written again") {
        write(path, "another");
    }
    SECTION("the file was replaced by another") {
        write(files.path() / "new", "two");
        std::filesystem::rename(files.path() / "new", path);
    }
    // The first deck keeps the waveform of what it plays.
    kool_spin.put(1, {.id = 2, .path = path});
    kool_spin.found(kool_spin.asked(window, path), 100.0);
    CHECK(window.says("deck2Tempo", "100.0"));
    CHECK(window.text("deck1Tempo") == "126.0");

    // On the same deck, it replaces it.
    kool_spin.put(0, {.id = 3, .path = path});
    CHECK(window.says("deck1Tempo", "100.0"));
}

TEST_CASE("Analyses: one file by two paths", "[ui]") {
    Environment environment;
    environment.set("QT_QPA_PLATFORM", "offscreen");
    const Files files;
    const std::filesystem::path path = files.path() / "a.wav";
    write(path, "one");
    std::filesystem::create_symlink(path, files.path() / "b.wav");
    FakeKoolSpin kool_spin;
    Window window{kool_spin.dir()};
    kool_spin.attach(window);
    kool_spin.put(0, {.id = 1, .path = path});
    const std::uint32_t request = kool_spin.asked(window, path);
    kool_spin.put(1, {.id = 2, .path = files.path() / "b.wav"});
    CHECK(!kool_spin.asks_again(window, Milliseconds{300}));
    kool_spin.found(request, 126.0);
    CHECK(window.says("deck1Tempo", "126.0"));
    CHECK(window.says("deck2Tempo", "126.0"));
}

TEST_CASE("Analyses: a file that has gone", "[ui]") {
    Environment environment;
    environment.set("QT_QPA_PLATFORM", "offscreen");
    const Files files;
    FakeKoolSpin kool_spin;
    Window window{kool_spin.dir()};
    kool_spin.attach(window);
    kool_spin.put(0, {.id = 1, .path = files.path() / "gone.wav"});
    CHECK(window.says("deck1Waveform", "No waveform: No such file or directory"));
    kool_spin.send_files();
    CHECK(!kool_spin.asks_again(window, Milliseconds{300}));
}
