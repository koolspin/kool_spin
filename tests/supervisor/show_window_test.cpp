// SPDX-License-Identifier: GPL-3.0-or-later
// `kool_spin --ui` while a session is running, when the session doesn't show
// its window (specs/ui-process/spec.md requirement 13). The acceptance tests
// cover the sessions that do.

#include "show_window.h"

#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/listener.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/runtime_dir.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <poll.h>
#include <unistd.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>

namespace {

namespace msg = ks::ipc::msg;
using ks::supervisor::show_running_window;
using namespace std::chrono_literals;

/// Only a hang takes this long.
constexpr std::chrono::seconds kLong{30};

/// A runtime directory of its own, removed at the end.
class RuntimeDir {
public:
    RuntimeDir() {
        std::string name = (std::filesystem::temp_directory_path() / "ks-show-XXXXXX").string();
        REQUIRE(::mkdtemp(name.data()) != nullptr);
        path_ = std::filesystem::canonical(name);
    }
    RuntimeDir(const RuntimeDir&) = delete;
    RuntimeDir& operator=(const RuntimeDir&) = delete;
    RuntimeDir(RuntimeDir&&) = delete;
    RuntimeDir& operator=(RuntimeDir&&) = delete;
    ~RuntimeDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

/// Accepts one client on a thread of its own, reads its Hello and its ShowUi,
/// and answers that with `answer`, or hangs up if there's none.
class OneShow {
public:
    OneShow(const std::filesystem::path& dir, std::optional<ks::ipc::Message> answer) {
        std::expected<ks::ipc::Listener, std::error_code> listener = ks::ipc::Listener::open(dir);
        REQUIRE(listener.has_value());
        listener_ = std::make_unique<ks::ipc::Listener>(std::move(*listener));
        thread_ = std::thread{[this, answer = std::move(answer)] { serve(answer); }};
    }
    OneShow(const OneShow&) = delete;
    OneShow& operator=(const OneShow&) = delete;
    OneShow(OneShow&&) = delete;
    OneShow& operator=(OneShow&&) = delete;
    ~OneShow() { join(); }

    /// The ShowUi's token, or nothing if none came.
    std::optional<std::string> token() {
        join();
        return token_;
    }

private:
    void join() {
        if (thread_.joinable()) {
            thread_.join();
        }
    }

    void serve(const std::optional<ks::ipc::Message>& answer) {
        const auto deadline = std::chrono::steady_clock::now() + kLong;
        std::optional<ks::ipc::Fd> socket;
        while (!socket && std::chrono::steady_clock::now() < deadline) {
            auto accepted = listener_->accept(::geteuid());
            if (accepted && *accepted) {
                socket = std::move(**accepted);
            } else {
                std::this_thread::sleep_for(1ms);
            }
        }
        if (!socket) {
            return;
        }
        ks::ipc::Connection connection{std::move(*socket)};
        while (!token_ && std::chrono::steady_clock::now() < deadline) {
            const auto received = connection.receive();
            if (!received) {
                return;
            }
            if (!*received) {
                pollfd ready{.fd = connection.socket(), .events = POLLIN, .revents = 0};
                static_cast<void>(::poll(&ready, 1, 100));
                continue;
            }
            const auto message = ks::ipc::decode((*received)->frame);
            if (!message) {
                return;
            }
            if (const auto* const show = std::get_if<msg::ShowUi>(&message->body)) {
                token_ = show->token;
                if (answer) {
                    reply(connection, message->request_id, *answer);
                }
            }
        }
    }

    static void reply(ks::ipc::Connection& connection, std::uint32_t id, ks::ipc::Message message) {
        message.request_id = id;
        if (const auto frame = ks::ipc::encode(message);
            frame && connection.send(*frame, {}) && connection.flush()) {
            // Read before this end closes.
            pollfd closed{.fd = connection.socket(), .events = POLLIN, .revents = 0};
            static_cast<void>(::poll(&closed, 1, 30'000));
        }
    }

    std::unique_ptr<ks::ipc::Listener> listener_;
    std::optional<std::string> token_;
    std::thread thread_;
};

/// Why the window wasn't shown, or an empty string if it was.
std::string failure(const std::expected<void, std::string>& shown) {
    return shown ? std::string{} : shown.error();
}

} // namespace

TEST_CASE("Show window: the session has ended", "[supervisor]") {
    const RuntimeDir dir;
    // Nobody holds the lock.
    std::expected<ks::ipc::LockFile, ks::ipc::LockFile::Failure> lock =
        ks::ipc::LockFile::acquire(dir.path(), ks::ipc::kSupervisorLockName);
    REQUIRE(lock.has_value());
    {
        const ks::ipc::LockFile released = std::move(*lock);
    }
    CHECK(failure(show_running_window(dir.path(), "", kLong)) == "it ended");
}

TEST_CASE("Show window: no socket in time", "[supervisor]") {
    const RuntimeDir dir;
    const std::expected<ks::ipc::LockFile, ks::ipc::LockFile::Failure> lock =
        ks::ipc::LockFile::acquire(dir.path(), ks::ipc::kSupervisorLockName);
    REQUIRE(lock.has_value());
    CHECK(failure(show_running_window(dir.path(), "", 60ms)).starts_with("can't connect to it: "));
}

TEST_CASE("Show window: the answers", "[supervisor]") {
    const RuntimeDir dir;

    SECTION("shown") {
        OneShow session{dir.path(), ks::ipc::Message{.request_id = 0, .body = msg::UiShown{}}};
        CHECK(failure(show_running_window(dir.path(), "a-token", kLong)).empty());
        CHECK(session.token() == "a-token");
    }

    SECTION("refused") {
        OneShow session{dir.path(),
                        ks::ipc::Message{.request_id = 0,
                                         .body = msg::Error{.code = ks::ipc::ErrorCode::Unavailable,
                                                            .text = "ks-ui exited"}}};
        CHECK(failure(show_running_window(dir.path(), "", kLong)) == "ks-ui exited");
        CHECK(session.token() == "");
    }

    SECTION("hung up") {
        OneShow session{dir.path(), std::nullopt};
        CHECK(failure(show_running_window(dir.path(), "", kLong)) == "it closed the connection");
        CHECK(session.token().has_value());
    }

    SECTION("a token that isn't one is left out") {
        const std::string bad = GENERATE(std::string(257, 'a'), std::string{"\xff\xfe"});
        OneShow session{dir.path(), ks::ipc::Message{.request_id = 0, .body = msg::UiShown{}}};
        CHECK(failure(show_running_window(dir.path(), bad, kLong)).empty());
        CHECK(session.token() == "");
    }

    SECTION("none in time") {
        // Listens, and never accepts.
        const std::expected<ks::ipc::Listener, std::error_code> silent =
            ks::ipc::Listener::open(dir.path());
        REQUIRE(silent.has_value());
        CHECK(failure(show_running_window(dir.path(), "", 60ms)) ==
              "its window didn't answer in time");
    }
}
