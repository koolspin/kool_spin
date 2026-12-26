// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// A supervisor for the ui-process acceptance tests that does only what the
/// test tells it to, with one client, so that the test decides what arrives
/// when.

#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/listener.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/segment.h>
#include <ks/ipc/state.h>

#include "ui_support.h"
#include <catch2/catch_test_macros.hpp>
#include <poll.h>
#include <unistd.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <system_error>
#include <utility>

namespace ks::ui_process::test {

class FakeSupervisor {
public:
    FakeSupervisor() {
        std::expected<ipc::Listener, std::error_code> listener = ipc::Listener::open(dir_.path());
        REQUIRE(listener.has_value());
        listener_ = std::make_unique<ipc::Listener>(std::move(*listener));
        std::expected<ipc::SegmentFactory, std::error_code> factory =
            ipc::SegmentFactory::open(dir_.path());
        REQUIRE(factory.has_value());
        std::expected<ipc::Fd, std::error_code> state =
            factory->create(ipc::SegmentKind::EngineState, ipc::kEngineStateLayoutVersion,
                            ipc::kEngineStateSegmentSize);
        REQUIRE(state.has_value());
        state_ = std::move(*state);
    }

    [[nodiscard]] const std::filesystem::path& dir() const noexcept { return dir_.path(); }

    /// Waits for the client, and welcomes it. Whether it came.
    [[nodiscard]] bool welcome() {
        std::optional<ipc::Fd> socket;
        static_cast<void>(eventually([&] {
            auto accepted = listener_->accept(::geteuid());
            if (accepted && *accepted) {
                socket = std::move(**accepted);
            }
            return socket.has_value();
        }));
        if (!socket) {
            return false;
        }
        connection_ = std::make_unique<ipc::Connection>(std::move(*socket));
        const std::optional<Received> hello = processes::test::receive(*connection_);
        const std::array<int, 1> fds{state_.get()};
        return hello &&
               processes::test::send(
                   *connection_,
                   {.request_id = hello->message.request_id, .body = ipc::msg::Welcome{}}, fds);
    }

    /// Sends the client `body`, with request ID `id`.
    template <typename Body>
    void send(std::uint32_t id, Body body) {
        const bool sent = processes::test::send(
            *connection_, ipc::Message{.request_id = id, .body = std::move(body)});
        REQUIRE(sent);
    }

    /// The next message from the client, which must come.
    [[nodiscard]] ipc::Message receive() {
        std::optional<Received> received = processes::test::receive(*connection_);
        REQUIRE(received.has_value());
        return received ? std::move(received->message) : ipc::Message{};
    }

    /// Whether something from the client arrives within `time`.
    [[nodiscard]] bool hears(std::chrono::milliseconds time) const {
        pollfd ready{.fd = connection_->socket(), .events = POLLIN, .revents = 0};
        return ::poll(&ready, 1, static_cast<int>(time.count())) == 1;
    }

    /// Hangs up, as a supervisor that dies does.
    void die() { connection_.reset(); }

private:
    Files dir_;
    ipc::Fd state_;
    std::unique_ptr<ipc::Listener> listener_;
    std::unique_ptr<ipc::Connection> connection_;
};

} // namespace ks::ui_process::test
