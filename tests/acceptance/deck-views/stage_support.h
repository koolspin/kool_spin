// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The real window, with an engine that the test plays (specs/deck-views/spec.md
// requirement 29): its state and the command ring are in the test's own memory,
// and no socket or thread is involved, so this runs in a build loop's sandbox.
//
// The window is worked as a user would, through the items below, which the tests
// find by objectName. N is a deck's number, from 1 to 4. A button is pressed in
// its middle.
//
//   deckNPanel          the panel
//   deckNName, deckNPanelTempo, deckNPosition, deckNLeft, deckNLength,
//   deckNState, deckNRate, deckNTrimText    its text
//   deckNOverview       the overview; `pictures` counts the pictures it has made
//   deckNOverviewPosition, deckNOverviewCue its two lines
//   deckNCue, deckNPlay, deckNSlower, deckNFaster, deckNPhones,
//   deckNSideA, deckNSideThru, deckNSideB   buttons
//   deckNTempoSlider, deckNFader, deckNTrim sliders
//   deckNRowCue         the cue point's line in the deck's row
//   deckNPath, deckNLoad                    in the library's place
//   crossfader, mainLevel, headphoneLevel, cueMix    sliders
//   mainLevelText, headphoneLevelText       their values
//   mainMeter           the main output's meter: all of it. Its `left_level` and
//                       `right_level` are how much of each bar is filled, from 0
//                       to 1
//   mainMeterText, mainMeterLeft, mainMeterRight    its name and its bars, filled
//                       or not
//   mainLimit           its light; it's `lit` or not
//   showTwo, showFour   buttons
//   library             the library's place
//   waveforms           the rows; `decks` is how many it shows
//
// A button that can be lit has `lit`. A slider has `position`, from 0 at its
// left or its bottom to 1, and `travel`, how many pixels the hand moves to take
// it from one end to the other. One that's taller than it's wide is upright. A
// line's middle is the place it marks, and it's hidden when there's none.

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/ipc/command.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/segment.h>
#include <ks/ipc/seqlock.h>
#include <ks/ipc/spsc_ring.h>
#include <ks/ipc/state.h>
#include <ks/ui/window.h>
#include <ks/ui_model/waveform.h>

#include "model_support.h"
#include "waveform_support.h"
#include "window_support.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/interfaces/catch_interfaces_reporter.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>
#include <qpa/qwindowsysteminterface.h>

#include <QColor>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QImage>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QObject>
#include <QPoint>
#include <QPointF>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QRectF>
#include <QSharedPointer>
#include <QString>
#include <QVariant>
#include <QWheelEvent>
#include <Qt>
#include <QtGlobal>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ks::deck_views::test {

using ui_process::test::Milliseconds;
using ui_process::test::Window;

/// The engine that the window sees.
class PlayedEngine {
public:
    static constexpr std::uint32_t kSlot = 5;

    PlayedEngine() {
        std::expected<ipc::SegmentFactory, std::error_code> factory =
            ipc::SegmentFactory::open(dir_.path());
        REQUIRE(factory.has_value());
        state_fd_ = create(*factory, ipc::SegmentKind::EngineState, ipc::kEngineStateLayoutVersion,
                           ipc::kEngineStateSegmentSize);
        ring_fd_ = create(*factory, ipc::SegmentKind::CommandRing, ipc::kCommandRingLayoutVersion,
                          ipc::kCommandRingSegmentSize);
        state_region_ = std::make_unique<ipc::Region>(map_state(ipc::Access::ReadWrite));
        ring_region_ = std::make_unique<ipc::Region>(map_ring());
        state_ = state_region_->at<ipc::EngineState>(ipc::kSegmentHeaderSize);
        auto* const ring = ring_region_->at<ipc::CommandRing>(ipc::kSegmentHeaderSize);
        REQUIRE(state_ != nullptr);
        REQUIRE(ring != nullptr);
        commands_ =
            std::make_unique<ipc::RingConsumer<ipc::CommandSlot, ipc::kCommandRingCapacity>>(*ring);
        for (std::size_t i = 0; i < ipc::kStateDecks; ++i) {
            std::span{decks}[i].rate = 1.0;
            std::span{channels}[i] = {.trim_db = 0.0,
                                      .fader = 1.0,
                                      .side = i % 2 == 0 ? client::Side::A : client::Side::B,
                                      .cue = false};
        }
        mixer.crossfader = 0.5;
        mixer.crossfader_transition = 1.0;
        publish();
    }

    /// What the window reads and writes; without a ring if `ring` is false.
    [[nodiscard]] std::shared_ptr<client::Controls> controls(bool ring = true) const {
        return std::make_shared<client::Controls>(client::make_controls(
            map_state(ipc::Access::ReadOnly), map_ring(), ring ? kSlot : ipc::kStateClients));
    }

    /// Publishes all of the state, a heartbeat later.
    void publish() {
        ++heartbeat_;
        for (std::size_t i = 0; i < ipc::kStateDecks; ++i) {
            const client::DeckInfo& deck = std::span{decks}[i];
            ipc::DeckState block{};
            block.heartbeat = heartbeat_;
            block.flags =
                (deck.loaded ? ipc::kDeckLoaded : 0) | (deck.playing ? ipc::kDeckPlaying : 0) |
                (deck.waiting ? ipc::kDeckWaiting : 0) | (deck.complete ? ipc::kDeckComplete : 0);
            block.track_id = deck.track_id;
            block.track_sample_rate = deck.track_sample_rate;
            block.track_frames = deck.track_frames;
            block.frames_ready = deck.frames_ready;
            block.position = std::bit_cast<std::uint64_t>(deck.position);
            block.rate = std::bit_cast<std::uint64_t>(deck.rate);
            block.cue = std::bit_cast<std::uint64_t>(deck.cue);
            block.host_time = static_cast<std::uint64_t>(
                std::chrono::nanoseconds{Clock::now().time_since_epoch()}.count());
            ipc::SeqlockWriter<ipc::DeckState>{std::span{state_->decks}[i]}.write(block);
        }
        ipc::MixerState block{};
        block.heartbeat = heartbeat_;
        for (std::size_t i = 0; i < ipc::kStateDecks; ++i) {
            const client::ChannelInfo& channel = std::span{channels}[i];
            std::span{block.channels}[i] = {.trim_db =
                                                std::bit_cast<std::uint64_t>(channel.trim_db),
                                            .fader = std::bit_cast<std::uint64_t>(channel.fader),
                                            .side = static_cast<std::uint64_t>(channel.side),
                                            .cue = channel.cue ? 1U : 0U};
        }
        block.crossfader = std::bit_cast<std::uint64_t>(mixer.crossfader);
        block.crossfader_transition = std::bit_cast<std::uint64_t>(mixer.crossfader_transition);
        block.main_level_db = std::bit_cast<std::uint64_t>(mixer.main_level_db);
        block.headphone_level_db = std::bit_cast<std::uint64_t>(mixer.headphone_level_db);
        block.cue_mix = std::bit_cast<std::uint64_t>(mixer.cue_mix);
        block.bus_cue = 2;
        ipc::SeqlockWriter<ipc::MixerState>{state_->mixer}.write(block);
        ipc::EngineStatus status{};
        status.heartbeat = heartbeat_;
        status.sample_rate = 44'100;
        status.output_state = 1;
        std::span{status.clients}[kSlot] = {.flags = ipc::kClientAttached,
                                            .commands_read = read_,
                                            .last_sequence = last_sequence_,
                                            .rejected = 0,
                                            .last_rejection = 0};
        ipc::SeqlockWriter<ipc::EngineStatus>{state_->status}.write(status);
        ipc::SeqlockWriter<ipc::MeterState>{state_->meters}.write(
            {.heartbeat = heartbeat_,
             .main_left = std::bit_cast<std::uint64_t>(meters.main_left),
             .main_right = std::bit_cast<std::uint64_t>(meters.main_right),
             .main_limited_frames = meters.main_limited_frames});
    }

    /// Reads the commands in the ring, does what they say, and publishes that.
    std::vector<Command> read() {
        std::vector<Command> all;
        while (const std::optional<ipc::CommandSlot> slot = commands_->try_pop()) {
            const Command command{.type = static_cast<ipc::CommandType>(slot->type),
                                  .target = slot->target,
                                  .payload = slot->payload};
            all.push_back(command);
            last_sequence_ = slot->sequence;
            ++read_;
            follow(command);
        }
        publish();
        return all;
    }

    std::array<client::DeckInfo, ipc::kStateDecks> decks{};
    std::array<client::ChannelInfo, ipc::kStateDecks> channels{};
    client::MixerInfo mixer;
    client::MeterInfo meters;

private:
    static ipc::Fd create(ipc::SegmentFactory& factory, ipc::SegmentKind kind,
                          std::uint32_t version, std::size_t size) {
        std::expected<ipc::Fd, std::error_code> segment = factory.create(kind, version, size);
        REQUIRE(segment.has_value());
        return std::move(*segment);
    }

    [[nodiscard]] ipc::Region map_state(ipc::Access access) const {
        std::expected<ipc::Region, ipc::MapFailure> region = ipc::Region::map(
            state_fd_.get(), ipc::SegmentKind::EngineState, ipc::kEngineStateLayoutVersion, access);
        REQUIRE(region.has_value());
        return std::move(*region);
    }

    [[nodiscard]] ipc::Region map_ring() const {
        std::expected<ipc::Region, ipc::MapFailure> region =
            ipc::Region::map(ring_fd_.get(), ipc::SegmentKind::CommandRing,
                             ipc::kCommandRingLayoutVersion, ipc::Access::ReadWrite);
        REQUIRE(region.has_value());
        return std::move(*region);
    }

    void follow(const Command& command) {
        const bool on_deck = command.target < ipc::kStateDecks;
        REQUIRE(on_deck);
        client::ChannelInfo& channel = std::span{channels}[command.target];
        switch (command.type) {
        case ipc::CommandType::SetTrim:
            channel.trim_db = real(command);
            break;
        case ipc::CommandType::SetFader:
            channel.fader = real(command);
            break;
        case ipc::CommandType::SetCrossfaderAssign:
            channel.side = static_cast<client::Side>(command.payload[0]);
            break;
        case ipc::CommandType::SetChannelCue:
            channel.cue = command.payload[0] != 0;
            break;
        case ipc::CommandType::SetCrossfader:
            mixer.crossfader = real(command);
            break;
        case ipc::CommandType::SetMainLevel:
            mixer.main_level_db = real(command);
            break;
        case ipc::CommandType::SetHeadphoneLevel:
            mixer.headphone_level_db = real(command);
            break;
        case ipc::CommandType::SetCueMix:
            mixer.cue_mix = real(command);
            break;
        default:
            obey(std::span{decks}[command.target], command);
        }
    }

    ui_process::test::Files dir_;
    ipc::Fd state_fd_;
    ipc::Fd ring_fd_;
    std::unique_ptr<ipc::Region> state_region_;
    std::unique_ptr<ipc::Region> ring_region_;
    ipc::EngineState* state_ = nullptr;
    std::unique_ptr<ipc::RingConsumer<ipc::CommandSlot, ipc::kCommandRingCapacity>> commands_;
    std::uint64_t heartbeat_ = 0;
    std::uint64_t read_ = 0;
    std::uint64_t last_sequence_ = 0;
};

/// A key, as a platform reports it. X11 and Wayland give a scan code, and a
/// virtual key that Shift changes; macOS gives only a virtual key, which Shift
/// doesn't change, and which is 0 for A.
struct Key {
    Qt::Key key = Qt::Key_unknown;
    quint32 scan_code = 0;
    quint32 virtual_key = 0;
};

/// Qt, for all of a test's sections: in a second QGuiApplication of a process,
/// animations stand still.
class SharedApplication {
public:
    SharedApplication() {
        if (!application()) {
            static ui_process::test::Arguments arguments;
            application() = std::make_unique<QGuiApplication>(arguments.argc(), arguments.argv());
        }
    }
    /// Before main() returns: Qt can't be ended after that.
    static void stop() { application().reset(); }

private:
    static std::unique_ptr<QGuiApplication>& application() {
        static std::unique_ptr<QGuiApplication> application;
        return application;
    }
};

class ApplicationListener : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;
    void testRunEnded(const Catch::TestRunStats& /*stats*/) override { SharedApplication::stop(); }
};

/// The name of deck `deck`'s item `what`; decks are counted from 0.
inline std::string named(std::size_t deck, std::string_view what) {
    return std::format("deck{}{}", deck + 1, what);
}

/// Works a window: its items, by name, the mouse, and the keyboard.
class Hands {
public:
    explicit Hands(Window& window) noexcept : window_{&window} {}

    // ---- Items ---------------------------------------------------------------------

    [[nodiscard]] QQuickItem& item(std::string_view name) const {
        CAPTURE(name);
        QQuickItem* const found = window_->item(name);
        REQUIRE(found != nullptr);
        return *found;
    }
    [[nodiscard]] QVariant property(std::string_view name, const char* what) const {
        const QVariant value = item(name).property(what);
        CAPTURE(name, what);
        REQUIRE(value.isValid());
        return value;
    }
    [[nodiscard]] bool lit(std::string_view name) const { return property(name, "lit").toBool(); }
    [[nodiscard]] double position(std::string_view name) const {
        return property(name, "position").toDouble();
    }
    /// Where the item is, in the window.
    [[nodiscard]] QRectF place(std::string_view name) const {
        const QQuickItem& found = item(name);
        return found.mapRectToScene(QRectF{0.0, 0.0, found.width(), found.height()});
    }

    // ---- The mouse -----------------------------------------------------------------

    void mouse_down(QPointF at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton, modifiers);
    }
    void mouse_move(QPointF at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse(QEvent::MouseMove, at, Qt::NoButton, Qt::LeftButton, modifiers);
    }
    void mouse_up(QPointF at, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton, modifiers);
    }
    void mouse_down(std::string_view name, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse_down(place(name).center(), modifiers);
    }
    void mouse_up(std::string_view name, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        mouse_up(place(name).center(), modifiers);
    }
    void click(std::string_view name) {
        mouse_down(name);
        mouse_up(name);
    }
    /// As Qt reports it: the second press is one, and then a double-click too.
    void double_click(std::string_view name) {
        const QPointF at = place(name).center();
        click(name);
        mouse_down(at);
        mouse(QEvent::MouseButtonDblClick, at, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        mouse_up(at);
    }
    void wheel(std::string_view name, int clicks,
               Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        const QPointF at = place(name).center();
        QWheelEvent event{at,
                          window_->window().mapToGlobal(at),
                          QPoint{},
                          QPoint{0, 120 * clicks},
                          Qt::NoButton,
                          modifiers,
                          Qt::NoScrollPhase,
                          false};
        event.setTimestamp(timestamp());
        QCoreApplication::sendEvent(&window_->window(), &event);
    }
    /// The way, in pixels, that takes the slider called `name` `part` of its
    /// travel, up or to the right.
    [[nodiscard]] QPointF way(std::string_view name, double part) const {
        const double pixels = part * property(name, "travel").toDouble();
        const QRectF at = place(name);
        return at.height() > at.width() ? QPointF{0.0, -pixels} : QPointF{pixels, 0.0};
    }

    // ---- The keyboard --------------------------------------------------------------

    void key_down(const Key& key, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                  bool repeat = false) {
        send(QEvent::KeyPress, key, modifiers, repeat);
    }
    void key_up(const Key& key, Qt::KeyboardModifiers modifiers = Qt::NoModifier,
                bool repeat = false) {
        send(QEvent::KeyRelease, key, modifiers, repeat);
    }
    void type(const Key& key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        key_down(key, modifiers);
        key_up(key, modifiers);
    }

private:
    static quint64 timestamp() {
        return static_cast<quint64>(
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch())
                .count());
    }

    void mouse(QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons buttons,
               Qt::KeyboardModifiers modifiers) {
        QMouseEvent event{type, at, window_->window().mapToGlobal(at), button, buttons, modifiers};
        event.setTimestamp(timestamp());
        QCoreApplication::sendEvent(&window_->window(), &event);
    }

    void send(QEvent::Type type, const Key& key, Qt::KeyboardModifiers modifiers, bool repeat) {
        QKeyEvent event{type, key.key, modifiers, key.scan_code, key.virtual_key, 0, {}, repeat};
        event.setTimestamp(timestamp());
        QCoreApplication::sendEvent(&window_->window(), &event);
    }

    Window* window_;
};

/// The window, and the engine that it shows.
struct Set {
    PlayedEngine engine;
    Window window;
};

/// The window with an engine that the test plays, and what works it. Qt starts
/// before the window, which would start one of its own.
class Stage : SharedApplication, public Set, public Hands {
public:
    /// With a session, and a track on each of the first `loaded` decks.
    explicit Stage(std::size_t loaded = 4, bool ring = true) : Hands{window} {
        for (std::size_t i = 0; i < loaded; ++i) {
            load(i);
        }
        QQmlComponent component{qmlEngine(&window.window())};
        component.setData("import QtQuick; FrameAnimation { running: true }", {});
        counter_.reset(component.create());
        REQUIRE(counter_ != nullptr);
        window.made_up().connect(engine.controls(ring));
        window.made_up().set_files(files_);
        frames(3);
    }

    /// Puts a track of 10 s on deck `deck`, paused at its start, with the ID
    /// `deck` + 1 and no waveform.
    void load(std::size_t deck, const std::string& name = "a track.wav") {
        std::span{engine.decks}[deck] = loaded_deck(deck + 1);
        std::span{files_.decks}[deck] = {.track_id = deck + 1, .path = "/music/" + name};
        engine.publish();
        window.made_up().set_files(files_);
    }

    /// Track `deck` + 1 gets a waveform whose points are all `point`.
    void analyze(std::size_t deck, ipc::WaveformPoint point, double bpm = 120.0) {
        window.made_up().set_waveform(
            deck + 1,
            std::make_shared<const ui_model::TrackWaveform>(ui_model::make_waveform(
                waveforms::test::make_analysis(441'000, 44'100, bpm, 0.0, point), 44'100)));
    }

    /// Lets the window have `count` frames, with the engine alive. With 2, all of
    /// the last one comes after what the test has just done. The window reads the
    /// engine's state in its animations, which don't go in step with its drawing
    /// here, so it's their steps that count; then it's drawn, for its layout.
    void frames(int count = 2) {
        const auto steps = [this] { return counter_->property("currentFrame").toInt(); };
        const int before = steps();
        REQUIRE(until([&] { return steps() >= before + count; }));
        bool drawn = false;
        const QMetaObject::Connection drawing =
            QObject::connect(&window.window(), &QQuickWindow::afterAnimating, &window.window(),
                             [&drawn] { drawn = true; });
        window.window().update();
        REQUIRE(until([&] { return drawn; }));
        QObject::disconnect(drawing);
    }

    /// Runs the event loop until `done()` is true, with the engine alive.
    template <typename Done>
    bool until(Done done) {
        return window.until([&] {
            engine.publish();
            return done();
        });
    }

    /// The commands that the window has sent since the last time, once it has
    /// drawn a frame; the engine has done what they say, and the window shows it.
    std::vector<Command> commands() {
        frames();
        std::vector<Command> all = engine.read();
        frames();
        // What the window makes of the answer must be nothing.
        CHECK(engine.read().empty());
        return all;
    }

    /// The window is the active one, or none is.
    void activate(bool active) {
        QWindowSystemInterface::handleFocusWindowChanged(active ? &window.window() : nullptr,
                                                         Qt::ActiveWindowFocusReason);
        QWindowSystemInterface::flushWindowSystemEvents();
        REQUIRE(window.window().isActive() == active);
    }

    // ---- What it looks like --------------------------------------------------------

    /// A picture of all of the window. Not grabWindow(): Qt's offscreen platform
    /// gives a window a surface of only 100 x 100 pixels.
    [[nodiscard]] QImage picture() {
        frames();
        const QSharedPointer<QQuickItemGrabResult> grab =
            window.window().contentItem()->grabToImage();
        REQUIRE(grab != nullptr);
        bool ready = false;
        QObject::connect(grab.get(), &QQuickItemGrabResult::ready, grab.get(),
                         [&ready] { ready = true; });
        REQUIRE(until([&] { return ready; }));
        const QImage image = grab->image();
        REQUIRE(!image.isNull());
        if (qEnvironmentVariableIsSet("KS_SAVE_PICTURES")) {
            image.save(qEnvironmentVariable("KS_SAVE_PICTURES") +
                       QStringLiteral("/panels-%1.png").arg(++pictures_));
        }
        return image;
    }

private:
    ipc::msg::DeckFiles files_;
    /// Counts the steps of the window's animations.
    std::unique_ptr<QObject> counter_;
    int pictures_ = 0;
};

} // namespace ks::deck_views::test
