// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/waveforms/spec.md: the waveforms in the real
// window (requirements 6 to 13, 18, 19, and 22).

#include <ks/ipc/command.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/colors.h>
#include <ks/ui_model/waveform.h>

#include "canvas_support.h"
#include "fake_kool_spin.h"
#include "jobs_support.h"
#include "ui_support.h"
#include "window_support.h"
#include "xvfb_support.h"
#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QImage>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QSharedPointer>
#include <QString>
#include <QVariant>
#include <QWheelEvent>
#include <Qt>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace {

// CHECK(!x) rather than CHECK_FALSE(x), whose flags clang-tidy takes for a value
// out of range (optin.core.EnumCastOutOfRange).

using namespace ks::waveforms::test;
using namespace ks::ui_process::test;
using ks::engine_restart::test::real_of;
using ks::engine_restart::test::start_playing;
using ks::engine_restart::test::write_constant;
using ks::engine_restart::test::write_wav;
using ks::ipc::ErrorCode;
using ks::ui_model::Color;

/// Deck 1's row, in a picture of the waveform area. Not of the window: Qt's
/// offscreen platform gives a window a surface of only 100 x 100 pixels.
class FirstRow {
public:
    explicit FirstRow(Window& window) {
        QQuickItem* const area = window.item("waveforms");
        REQUIRE(area != nullptr);
        // Drawn in the next frame, from the event loop.
        const QSharedPointer<QQuickItemGrabResult> grab = area->grabToImage();
        REQUIRE(grab != nullptr);
        bool ready = false;
        QObject::connect(grab.get(), &QQuickItemGrabResult::ready, grab.get(),
                         [&ready] { ready = true; });
        REQUIRE(window.until([&] { return ready; }));
        image_ = grab->image();
        REQUIRE(!image_.isNull());
        if (const auto save = Environment::get("KS_SAVE_PICTURES")) {
            image_.save(QString::fromStdString(*save + "/window.png"));
        }
        width_ = image_.width();
        // One row for each deck shown (specs/deck-views/spec.md requirement 3).
        height_ = image_.height() / area->property("decks").toDouble();
        REQUIRE(std::isfinite(height_));
        span_ = area->property("span").toInt();
        REQUIRE(span_ > 0);
    }

    /// Whether the row has `color`, `seconds` from the playhead, and `up` of
    /// the way from its middle to its edge.
    [[nodiscard]] bool has(Color color, double seconds, double up) const {
        const double x = (width_ / 2.0) + (seconds * width_ / span_);
        const double y = (height_ / 2.0) - (up * height_ / 2.0);
        return has_color(image_, static_cast<int>(x), static_cast<int>(y), color);
    }

    [[nodiscard]] QImage picture() const {
        return image_.copy(0, 0, image_.width(), static_cast<int>(height_));
    }

private:
    QImage image_;
    double width_ = 0.0;
    double height_ = 0.0;
    int span_ = 0;
};

/// Takes pictures of deck 1's row until `right()` says that one is as it should
/// be: how soon a new position is drawn depends on the machine. Whether one was.
template <typename Right>
bool shown(Window& window, Right right) {
    return window.until([&] { return right(FirstRow{window}); });
}

/// Turns the mouse wheel over deck 2's row, by one click.
void wheel(Window& window, int click) {
    const QQuickItem* const area = window.item("waveforms");
    REQUIRE(area != nullptr);
    const QPointF at = area->mapToScene(QPointF{area->width() / 3.0, area->height() * 3.0 / 8.0});
    QWheelEvent event{at,
                      window.window().mapToGlobal(at),
                      QPoint{},
                      QPoint{0, 120 * click},
                      Qt::NoButton,
                      Qt::NoModifier,
                      Qt::NoScrollPhase,
                      false};
    QCoreApplication::sendEvent(&window.window(), &event);
}

int span(const Window& window) {
    const QQuickItem* const area = window.item("waveforms");
    REQUIRE(area != nullptr);
    return area->property("span").toInt();
}

/// 30 s of silence, with 100 ms of 1 kHz at half scale each second.
std::filesystem::path write_beeps(const std::filesystem::path& dir) {
    return write_wav(dir, "beeps.wav", 30, [](std::uint64_t n) {
        const std::uint64_t into = n % kRate;
        return into >= kRate / 10 ? 0.0
                                  : 0.5 * std::sin(2.0 * std::numbers::pi * 1'000.0 *
                                                   static_cast<double>(into) / kRate);
    });
}

/// An empty file of its own, for an analysis that the test makes up.
std::filesystem::path write_empty(const std::filesystem::path& dir, const std::string& name) {
    const std::filesystem::path path = dir / name;
    std::ofstream{path} << name;
    return path;
}

} // namespace

TEST_CASE("Waveform window: follows the engine", "[ui]") {
    needs_waveforms_in_window();
    const PrivateDisplay display;
    const Files files;
    const auto playing = start_playing(write_beeps(files.path()));
    Window window{playing->session.dir()};
    REQUIRE(window.says("deck1Name", "beeps.wav"));
    // With nothing to say, there's a waveform.
    REQUIRE(window.says("deck1Waveform", ""));
    REQUIRE(window.item("waveforms") != nullptr);

    // Paused, so that a picture is of a known moment.
    const auto seek = [&](double seconds) {
        playing->send(ks::ipc::CommandType::Seek, 0, seconds * kRate);
        REQUIRE(eventually([&] {
            const auto deck = playing->client.state.deck(0);
            return deck && std::abs(real_of(deck->position) - (seconds * kRate)) < 1.0;
        }));
    };
    // A beep starts at the playhead, and the next is a second later: 1 kHz at
    // half scale is a mid band of 0.8 x 0.7 of the row.
    seek(5.0);
    CHECK(shown(window, [](const FirstRow& row) {
        return std::ranges::all_of(std::array{-2.0, -1.0, 0.0, 1.0, 2.0}, [&](double beep) {
            // Not at half a second, where there's a grid line: 60 BPM is folded
            // into 120.
            return row.has(ks::ui_model::kMidBandColor, beep + 0.05, 0.4) &&
                   row.has(ks::ui_model::kRowColor, beep + 0.3, 0.4);
        });
    }));
    seek(12.5);
    CHECK(shown(window, [](const FirstRow& row) {
        return row.has(ks::ui_model::kRowColor, 0.05, 0.4) &&
               row.has(ks::ui_model::kMidBandColor, 0.55, 0.4);
    }));
    // Before the start, there's nothing.
    seek(0.0);
    CHECK(shown(window, [](const FirstRow& row) {
        return row.has(ks::ui_model::kMidBandColor, 0.05, 0.4) &&
               row.has(ks::ui_model::kRowColor, -0.95, 0.4);
    }));

    // It moves while it plays, and stands still while it doesn't.
    const QImage still = FirstRow{window}.picture();
    window.pump(Milliseconds{200});
    CHECK(FirstRow{window}.picture() == still);
    playing->play(0);
    REQUIRE(window.says("deck1State", "playing"));
    CHECK(window.until([&] { return FirstRow{window}.picture() != still; }));
    const QImage moving = FirstRow{window}.picture();
    CHECK(window.until([&] { return FirstRow{window}.picture() != moving; }));
    playing->play(0, false);
    REQUIRE(window.says("deck1State", "paused"));

    // The zoom, by keyboard and by mouse.
    CHECK(span(window) == 8);
    window.press(Qt::Key_Plus);
    CHECK(span(window) == 4);
    window.press(Qt::Key_Minus);
    window.press(Qt::Key_Minus);
    CHECK(span(window) == 16);
    wheel(window, 1);
    CHECK(span(window) == 8);
    wheel(window, -1);
    CHECK(span(window) == 16);
    seek(5.0);
    CHECK(shown(window, [](const FirstRow& row) {
        return row.has(ks::ui_model::kMidBandColor, 3.05, 0.4) &&
               row.has(ks::ui_model::kRowColor, 3.3, 0.4);
    }));

    CHECK(holds<msg::DeckUnloaded>(ask(playing->client, msg::UnloadDeck{.deck = 0})));
    REQUIRE(window.says("deck1Name", "empty"));
    CHECK(shown(window,
                [](const FirstRow& row) { return row.has(ks::ui_model::kRowColor, 0.05, 0.4); }));
    CHECK(window.text("deck1Waveform").empty());
}

TEST_CASE("Waveform window: analysis answers", "[ui]") {
    const PrivateDisplay display;
    const Files files;
    const std::filesystem::path a = write_empty(files.path(), "a.wav");
    const std::filesystem::path b = write_empty(files.path(), "b.wav");
    FakeKoolSpin kool_spin;
    Window window{kool_spin.dir()};
    kool_spin.attach(window);
    kool_spin.put(0, {.id = 1, .path = a});
    const std::uint32_t first = kool_spin.asked(window, a);
    CHECK(window.says("deck1Waveform", ks::ui_model::kAnalyzing));
    CHECK(window.text("deck2Waveform").empty());

    SECTION("found") {
        kool_spin.found(first, 126.0);
        CHECK(window.says("deck1Waveform", ""));
        CHECK(window.says("deck1Tempo", "126.0"));
        CHECK(window.text("deck2Tempo").empty());
        // The decks changed, but not this one.
        kool_spin.send_files();
        CHECK(!kool_spin.asks_again(window, Milliseconds{300}));
    }

    SECTION("refused") {
        kool_spin.failed(first, ErrorCode::Refused, "it has no audio");
        CHECK(window.says("deck1Waveform", "No waveform: it has no audio"));
        kool_spin.send_files();
        // Longer than it waits after an Unavailable.
        CHECK(!kool_spin.asks_again(window, Milliseconds{1'500}));
    }

    SECTION("unavailable, and then found") {
        kool_spin.failed(first, ErrorCode::Unavailable, "the worker crashed");
        const std::uint32_t second = kool_spin.asked(window, a);
        CHECK(second != first);
        CHECK(window.text("deck1Waveform") == ks::ui_model::kAnalyzing);
        kool_spin.found(second, 126.0);
        CHECK(window.says("deck1Tempo", "126.0"));
    }

    SECTION("a lost connection") {
        kool_spin.drop_library();
        const std::uint32_t second = kool_spin.asked(window, a);
        kool_spin.found(second, 126.0);
        CHECK(window.says("deck1Tempo", "126.0"));
    }

    SECTION("an invalid segment") {
        kool_spin.found(first, 126.0, 441'000, true);
        CHECK(window.until(
            [&] { return window.text("deck1Waveform").starts_with("No waveform: "); }));
        CHECK(window.text("deck1Tempo").empty());
        CHECK(!kool_spin.asks_again(window, Milliseconds{1'500}));
    }

    SECTION("a track that has left its deck") {
        kool_spin.put(0, {.id = 2, .path = b});
        const std::uint32_t second = kool_spin.asked(window, b);
        kool_spin.found(first, 126.0);
        kool_spin.found(second, 100.0);
        CHECK(window.says("deck1Tempo", "100.0"));
        // Its file's analysis was dropped, so it's asked for again.
        kool_spin.put(0, {.id = 3, .path = a});
        kool_spin.found(kool_spin.asked(window, a), 90.0);
        CHECK(window.says("deck1Tempo", "90.0"));
    }

    SECTION("the same file on two decks") {
        // Before the answer, and after it.
        kool_spin.put(1, {.id = 2, .path = a});
        CHECK(window.says("deck2Waveform", ks::ui_model::kAnalyzing));
        CHECK(!kool_spin.asks_again(window, Milliseconds{300}));
        kool_spin.found(first, 126.0);
        CHECK(window.says("deck1Tempo", "126.0"));
        CHECK(window.says("deck2Tempo", "126.0"));
        kool_spin.put(2, {.id = 3, .path = a});
        CHECK(window.says("deck3Tempo", "126.0"));
        CHECK(!kool_spin.asks_again(window, Milliseconds{300}));
    }

    SECTION("another length") {
        kool_spin.found(first, 126.0, 440'000);
        CHECK(window.says("deck1Waveform", ks::ui_model::kChangedFile));
        CHECK(window.text("deck1Tempo").empty());
    }

    SECTION("none yet, and the rest goes on") {
        kool_spin.to_ui(77, msg::Ping{});
        CHECK(kool_spin.from_ui(window) == ks::ipc::Message{.request_id = 77, .body = msg::Pong{}});
        window.fill("deck2Path", b);
        window.click("deck2Load");
        const ks::ipc::Message request = kool_spin.from_ui(window);
        const auto* const wanted = std::get_if<msg::LoadFile>(&request.body);
        REQUIRE(wanted != nullptr);
        CHECK(wanted->path == b.string());
    }
}

TEST_CASE("Waveform window: a slow analysis", "[ui]") {
    namespace jobs = ks::analysis_job::test;
    const PrivateDisplay display;
    const Files files;
    // The one library worker has a job that doesn't end, so the window's wait.
    SessionOptions options;
    options.worker = jobs::kFakeAnalysisWorkerPath;
    options.supervisor = {"--library-workers", "1"};
    const Session session{options};
    Client client = joined(session);
    const jobs::FakeJob endless = jobs::make_job(files.path(), "endless", {.end = "hang"});
    {
        const ks::ipc::Fd file = ks::decode::test::open_file(endless.file);
        const std::vector<int> fds{file.get()};
        REQUIRE(ks::processes::test::send(
            client.connection, {.request_id = client.next_request++, .body = msg::AnalyzeFile{}},
            fds));
    }
    REQUIRE(eventually([&] { return endless.worker().has_value(); }, kLong));

    Window window{session.dir()};
    REQUIRE(window.until([&] { return window.enabled("deck1Load"); }));
    const std::filesystem::path tone = write_constant(files.path(), "tone.wav", 600);
    for (const std::string deck : {"deck1", "deck2"}) {
        CAPTURE(deck);
        window.fill(deck + "Path", tone);
        window.click(deck + "Load");
        CHECK(window.says(deck + "Name", "tone.wav"));
        CHECK(window.says(deck + "Waveform", ks::ui_model::kAnalyzing));
        window.click(deck + "Play");
        CHECK(window.says(deck + "State", "playing"));
    }
    CHECK(window.text("deck1Waveform") == ks::ui_model::kAnalyzing);
    CHECK(window.text("sessionLine").empty());
}

TEST_CASE("Waveform window: no graphics driver", "[ui]") {
    // Offscreen, Qt draws in software by itself.
    Environment environment;
    for (const char* const name : {"DISPLAY", "WAYLAND_DISPLAY", "QT_QUICK_BACKEND"}) {
        environment.set(name, std::nullopt);
    }
    const Files files;
    const std::filesystem::path tone = write_constant(files.path(), "tone.wav", 600);
    const Session session;
    Window window{session.dir()};
    CHECK(window.says("waveformsText", ks::ui_model::kNoGraphics));
    CHECK(window.visible("waveformsText"));
    CHECK(std::ranges::any_of(window.log(), [](const std::string& line) {
        return line.contains(ks::ui_model::kNoGraphics);
    }));
    REQUIRE(window.until([&] { return window.enabled("deck1Load"); }));
    window.fill("deck1Path", tone);
    window.click("deck1Load");
    CHECK(window.says("deck1Name", "tone.wav"));
    window.click("deck1Play");
    CHECK(window.says("deck1State", "playing"));
}
