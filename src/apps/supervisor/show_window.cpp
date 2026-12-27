// SPDX-License-Identifier: GPL-3.0-or-later

#include "show_window.h"

#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/listener.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/runtime_dir.h>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>

namespace ks::supervisor {

namespace {

using Clock = std::chrono::steady_clock;

/// How often a session that is starting is tried.
constexpr std::chrono::milliseconds kConnectRetry{50};
constexpr std::uint32_t kHelloRequest = 1;
constexpr std::uint32_t kShowRequest = 2;

/// Connects to the supervisor in `dir`, which opens its socket only once its
/// engine is ready.
std::expected<ipc::Fd, std::string> connect_until(const std::filesystem::path& dir,
                                                  Clock::time_point deadline) {
    for (;;) {
        std::expected<ipc::Fd, std::error_code> socket =
            ipc::connect_to_supervisor(dir, ::geteuid());
        if (socket) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
            if (::fcntl(socket->get(), F_SETFL, O_NONBLOCK) == -1) {
                return std::unexpected{std::string{"its socket can't be used"}};
            }
            return std::move(*socket);
        }
        const auto lock = ipc::probe_lock(dir, ipc::kSupervisorLockName);
        if (lock && !lock->held) {
            return std::unexpected{std::string{"it ended"}};
        }
        if (Clock::now() >= deadline) {
            return std::unexpected{"can't connect to it: " + socket.error().message()};
        }
        std::this_thread::sleep_for(kConnectRetry);
    }
}

bool send(ipc::Connection& connection, const ipc::Message& message) {
    const std::expected<ipc::Frame, ipc::MessageError> frame = ipc::encode(message);
    return frame && connection.send(*frame, {}) && connection.flush();
}

} // namespace

std::expected<void, std::string> show_running_window(const std::filesystem::path& dir,
                                                     const std::string& token,
                                                     std::chrono::milliseconds timeout) {
    const Clock::time_point deadline = Clock::now() + timeout;
    std::expected<ipc::Fd, std::string> socket = connect_until(dir, deadline);
    if (!socket) {
        return std::unexpected{std::move(socket.error())};
    }
    ipc::Connection connection{std::move(*socket)};
    // A token that doesn't fit isn't one: the window is shown without it.
    const ipc::Message show{.request_id = kShowRequest, .body = ipc::msg::ShowUi{.token = token}};
    if (!send(connection,
              {.request_id = kHelloRequest, .body = ipc::msg::Hello{.name = "kool_spin --ui"}}) ||
        !(send(connection, show) ||
          send(connection, {.request_id = kShowRequest, .body = ipc::msg::ShowUi{}}))) {
        return std::unexpected{std::string{"it closed the connection"}};
    }
    for (;;) {
        const std::expected<std::optional<ipc::ReceivedFrame>, ipc::ConnectionFailure> received =
            connection.receive();
        if (!received) {
            return std::unexpected{std::string{"it closed the connection"}};
        }
        if (*received) {
            const std::expected<ipc::Message, ipc::MessageError> message =
                ipc::decode((*received)->frame);
            if (!message) {
                return std::unexpected{std::string{"it sent a message that doesn't decode"}};
            }
            if (const auto* const error = std::get_if<ipc::msg::Error>(&message->body)) {
                return std::unexpected{error->text};
            }
            if (std::holds_alternative<ipc::msg::UiShown>(message->body)) {
                return {};
            }
            continue;
        }
        const auto left =
            std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0) {
            return std::unexpected{std::string{"its window didn't answer in time"}};
        }
        pollfd ready{.fd = connection.socket(), .events = POLLIN, .revents = 0};
        static_cast<void>(::poll(&ready, 1, static_cast<int>(std::min<long long>(left, 60'000))));
    }
}

} // namespace ks::supervisor
