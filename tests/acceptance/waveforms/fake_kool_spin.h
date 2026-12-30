// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A kool_spin for the waveforms acceptance tests that does only what the test
// tells it to, so that the test decides what's on each deck, and what an
// analysis finds and when. The window connects to it twice: as the UI, and for
// its analyses (specs/waveforms/spec.md requirement 7).

#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/listener.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/segment.h>
#include <ks/ipc/seqlock.h>
#include <ks/ipc/state.h>

#include "ui_support.h"
#include "window_support.h"
#include <catch2/catch_test_macros.hpp>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace ks::waveforms::test {

using MessageBody = decltype(ipc::Message::body);
using processes::test::Received;
using ui_process::test::Window;

/// A track on a deck.
struct FakeTrack {
    std::uint64_t id = 0;
    std::filesystem::path path;
    std::uint64_t frames = 441'000;
};

class FakeKoolSpin {
public:
    FakeKoolSpin() {
        std::expected<ipc::Listener, std::error_code> listener = ipc::Listener::open(dir_.path());
        REQUIRE(listener.has_value());
        listener_ = std::make_unique<ipc::Listener>(std::move(*listener));
        std::expected<ipc::SegmentFactory, std::error_code> factory =
            ipc::SegmentFactory::open(dir_.path());
        REQUIRE(factory.has_value());
        factory_ = std::make_unique<ipc::SegmentFactory>(std::move(*factory));
        std::expected<ipc::Fd, std::error_code> state =
            factory_->create(ipc::SegmentKind::EngineState, ipc::kEngineStateLayoutVersion,
                             ipc::kEngineStateSegmentSize);
        REQUIRE(state.has_value());
        state_ = std::move(*state);
        std::expected<ipc::Region, ipc::MapFailure> region =
            ipc::Region::map(state_.get(), ipc::SegmentKind::EngineState,
                             ipc::kEngineStateLayoutVersion, ipc::Access::ReadWrite);
        REQUIRE(region.has_value());
        region_ = std::make_unique<ipc::Region>(std::move(*region));
        engine_ = region_->at<ipc::EngineState>(ipc::kSegmentHeaderSize);
        REQUIRE(engine_ != nullptr);
        ipc::EngineStatus status{};
        status.heartbeat = 1;
        status.sample_rate = 44'100;
        status.output_state = 1;
        ipc::SeqlockWriter<ipc::EngineStatus>{engine_->status}.write(status);
    }

    [[nodiscard]] const std::filesystem::path& dir() const noexcept { return dir_.path(); }

    /// Lets the window attach as the UI, with a session but no ring.
    void attach(Window& window) {
        REQUIRE(window.until([&] {
            accept();
            return ui_ != nullptr;
        }));
        answer_ui<ipc::msg::AttachUi>(window, ipc::msg::UiAttached{});
        // Unavailable would make it ask again for 5 s.
        answer_ui<ipc::msg::OpenRing>(
            window, ipc::msg::Error{.code = ipc::ErrorCode::NotSupported, .text = "no rings here"});
        answer_ui<ipc::msg::WatchDecks>(window, files_);
        REQUIRE(window.until([&] { return window.enabled("deck1Load"); }));
    }

    /// Puts `track`, wholly decoded and paused at its start, on deck `deck`, as
    /// the engine and then the supervisor say.
    void put(std::size_t deck, const FakeTrack& track) {
        ipc::DeckState state{};
        state.heartbeat = 1;
        state.flags = ipc::kDeckLoaded | ipc::kDeckComplete;
        state.track_id = track.id;
        state.track_sample_rate = 44'100;
        state.track_frames = track.frames;
        state.frames_ready = track.frames;
        state.rate = std::bit_cast<std::uint64_t>(1.0);
        ipc::SeqlockWriter<ipc::DeckState>{std::span{engine_->decks}[deck]}.write(state);
        std::span{files_.decks}[deck] = {.track_id = track.id, .path = track.path.string()};
        send_files();
    }

    void send_files() { send(*ui_, 0, files_); }

    /// Waits for the window to ask for an analysis, and checks that it's of the
    /// file `path`. Its request ID.
    [[nodiscard]] std::uint32_t asked(Window& window, const std::filesystem::path& path) {
        REQUIRE(window.until([&] {
            accept();
            return library_ != nullptr && hears(*library_);
        }));
        const Received received = next(*library_);
        REQUIRE(received.fds.size() == 1);
        REQUIRE(std::holds_alternative<ipc::msg::AnalyzeFile>(received.message.body));
        struct stat sent{};
        struct stat expected{};
        REQUIRE(::fstat(received.fds.front().get(), &sent) == 0);
        REQUIRE(::stat(path.c_str(), &expected) == 0);
        CHECK(sent.st_ino == expected.st_ino);
        return received.message.request_id;
    }

    /// Whether the window asks for another analysis within `time`.
    [[nodiscard]] bool asks_again(Window& window, processes::test::Milliseconds time) {
        window.pump(time);
        accept();
        return library_ != nullptr && hears(*library_);
    }

    /// Answers `request` with an analysis of `frames` frames at 44.1 kHz, with
    /// a grid at `bpm`, and a segment that's right, unless `backwards`.
    void found(std::uint32_t request, double bpm, std::uint64_t frames = 441'000,
               bool backwards = false) {
        const std::vector<std::uint64_t> beats{0, 22'050, 44'100, 66'150};
        ipc::msg::Analysis analysis{.hash_low = 1, .hash_high = 2, .hash_version = 2};
        analysis.beats_version = 2;
        analysis.loudness_version = 1;
        analysis.waveform_version = 1;
        analysis.sample_rate = 44'100;
        analysis.frames = frames;
        analysis.has_grid = true;
        analysis.bpm = bpm;
        analysis.beats = beats.size();
        analysis.frames_per_point = 441;
        analysis.points = ipc::waveform_points(frames, 441);

        std::expected<ipc::Fd, std::error_code> segment = factory_->create(
            ipc::SegmentKind::Analysis, ipc::kAnalysisLayoutVersion, ipc::kAnalysisSegmentSize);
        REQUIRE(segment.has_value());
        std::expected<ipc::Region, ipc::MapFailure> region =
            ipc::Region::map(segment->get(), ipc::SegmentKind::Analysis,
                             ipc::kAnalysisLayoutVersion, ipc::Access::ReadWrite);
        REQUIRE(region.has_value());
        std::vector<std::uint64_t> written = beats;
        if (backwards) {
            std::ranges::reverse(written);
        }
        const std::span<const std::byte> bytes = std::as_bytes(std::span{written});
        std::ranges::copy(bytes, region->bytes().subspan(ipc::kAnalysisBeatsOffset).begin());
        std::ranges::fill(region->bytes()
                              .subspan(ipc::kAnalysisWaveformOffset)
                              .first(static_cast<std::size_t>(analysis.points) * 3),
                          std::byte{200});
        const std::array<int, 1> fds{segment->get()};
        REQUIRE(processes::test::send(
            *library_,
            {.request_id = request, .body = ipc::msg::FileAnalyzed{.analysis = analysis}}, fds));
    }

    void failed(std::uint32_t request, ipc::ErrorCode code, std::string text) {
        send(*library_, request, ipc::msg::Error{.code = code, .text = std::move(text)});
    }

    /// Hangs up on the window's analyses.
    void drop_library() { library_.reset(); }

    /// The next message from the window as the UI, which must come.
    [[nodiscard]] ipc::Message from_ui(Window& window) {
        REQUIRE(window.until([&] { return hears(*ui_); }));
        return next(*ui_).message;
    }

    void to_ui(std::uint32_t id, MessageBody body) { send(*ui_, id, std::move(body)); }

private:
    /// Welcomes whoever has connected.
    void accept() {
        for (;;) {
            auto accepted = listener_->accept(::geteuid());
            if (!accepted || !*accepted) {
                return;
            }
            ipc::Connection connection{std::move(**accepted)};
            const Received hello = next(connection);
            const auto* const body = std::get_if<ipc::msg::Hello>(&hello.message.body);
            REQUIRE(body != nullptr);
            const std::array<int, 1> fds{state_.get()};
            REQUIRE(processes::test::send(
                connection, {.request_id = hello.message.request_id, .body = ipc::msg::Welcome{}},
                fds));
            (body->name == "ks-ui" ? ui_ : library_) =
                std::make_unique<ipc::Connection>(std::move(connection));
        }
    }

    /// The next message, which must come.
    static Received next(ipc::Connection& connection) {
        std::optional<Received> received = processes::test::receive(connection);
        REQUIRE(received.has_value());
        return received ? std::move(*received) : Received{};
    }

    static bool hears(const ipc::Connection& connection) {
        pollfd ready{.fd = connection.socket(), .events = POLLIN, .revents = 0};
        return ::poll(&ready, 1, 0) == 1;
    }

    static void send(ipc::Connection& connection, std::uint32_t id, MessageBody body) {
        const ipc::Message message{.request_id = id, .body = std::move(body)};
        REQUIRE(processes::test::send(connection, message));
    }

    template <typename Request>
    void answer_ui(Window& window, MessageBody body) {
        const ipc::Message request = from_ui(window);
        REQUIRE(std::holds_alternative<Request>(request.body));
        send(*ui_, request.request_id, std::move(body));
    }

    ui_process::test::Files dir_;
    std::unique_ptr<ipc::Listener> listener_;
    std::unique_ptr<ipc::SegmentFactory> factory_;
    ipc::Fd state_;
    std::unique_ptr<ipc::Region> region_;
    ipc::EngineState* engine_ = nullptr;
    std::unique_ptr<ipc::Connection> ui_;
    std::unique_ptr<ipc::Connection> library_;
    ipc::msg::DeckFiles files_;
};

} // namespace ks::waveforms::test
