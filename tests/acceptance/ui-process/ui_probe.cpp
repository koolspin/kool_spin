// SPDX-License-Identifier: GPL-3.0-or-later
// ks_ui_probe: stands in for ks-ui in the ui-process acceptance tests, without
// Qt, and misbehaves on purpose. It takes ks-ui's arguments, connects to the
// supervisor as ks-ui does, and says what happens to it.
//
// Its folder, which the environment variable KS_UI_PROBE_DIR names, holds:
//
//   mode      read when the probe starts:
//             normal         attaches, and answers everything (the default)
//             exit           exits with status 3 at once
//             exit-on-cue    waits for the cue, then exits with status 3
//             never-attach   never connects, and ends on SIGTERM
//             attach-on-cue  waits for the cue, then as normal
//             no-pong        as normal, but never answers a Ping
//             late-pong      as normal, but answers each Ping after 1.5 s
//             pong-on-cue    as normal, but answers a Ping only once there's a
//                            cue
//             ignore-stop    as normal, but ignores Stop, SIGTERM, and the
//                            connection closing
//   cue       a file the test makes when the probe is to go on
//   report    what process_probe.cpp's report has, as far as "pid", "pgid",
//             "fd", "arg", and "end" go
//   events    a line for each thing that happens: "<pid> <event>", with
//             "started", "attached", "refused <why>", "ping", "pong",
//             "show <token>", "stop", "sigterm", or "lost"
//
// It exits after 120 s anyway, so nothing a failed test leaves runs for long.

#include <ks/ipc/connection.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/listener.h>
#include <ks/ipc/log.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/region.h>
#include <ks/ipc/segment.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>

#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace {

namespace msg = ks::ipc::msg;
using ks::ipc::Message;

constexpr int kFailed = 3;
/// The highest descriptor the report looks at.
constexpr int kMaxFd = 1024;

std::string descriptors() {
    std::string lines;
    for (int fd = 0; fd < kMaxFd; ++fd) {
        struct stat status{};
        if (::fstat(fd, &status) == 0) {
            lines +=
                std::format("fd {} {} {}\n", fd, static_cast<unsigned long long>(status.st_dev),
                            static_cast<unsigned long long>(status.st_ino));
        }
    }
    return lines;
}

std::string hex(std::string_view text) {
    if (text.empty()) {
        return "-";
    }
    std::string result;
    for (const char c : text) {
        result += std::format("{:02x}", static_cast<unsigned char>(c));
    }
    return result;
}

class Probe {
public:
    Probe(std::filesystem::path dir, std::vector<std::string> args)
        : dir_{std::move(dir)}, args_{std::move(args)} {}

    int run(const std::string& fds) {
        const std::string mode = read_mode();
        if (mode == "never-attach") {
            // Before the test hears that it has started.
            static_cast<void>(::sigemptyset(&sigterm_));
            static_cast<void>(::sigaddset(&sigterm_, SIGTERM));
            // NOLINTNEXTLINE(concurrency-mt-unsafe): there's no other thread
            static_cast<void>(::sigprocmask(SIG_BLOCK, &sigterm_, nullptr));
        }
        write_report(fds);
        note("started");
        write_log();
        if (mode == "exit") {
            return kFailed;
        }
        if (mode == "exit-on-cue") {
            wait_for_cue();
            return kFailed;
        }
        if (mode == "never-attach") {
            return wait_for_sigterm();
        }
        if (mode == "ignore-stop") {
            static_cast<void>(std::signal(SIGTERM, SIG_IGN));
        }
        if (mode == "attach-on-cue") {
            wait_for_cue();
        }
        return serve(mode);
    }

private:
    [[nodiscard]] std::string read_mode() const {
        std::ifstream in{dir_ / "mode"};
        std::string mode;
        in >> mode;
        return mode.empty() ? "normal" : mode;
    }

    [[nodiscard]] bool cued() const {
        std::error_code ignored;
        return std::filesystem::exists(dir_ / "cue", ignored);
    }

    void wait_for_cue() const {
        while (!cued()) {
            std::this_thread::sleep_for(std::chrono::milliseconds{5});
        }
    }

    /// Notes a SIGTERM, which a SIGKILL can't be mistaken for.
    [[nodiscard]] int wait_for_sigterm() const {
        int signal = 0;
        while (signal != SIGTERM) {
            if (::sigwait(&sigterm_, &signal) != 0) {
                return kFailed;
            }
        }
        note("sigterm");
        return 0;
    }

    /// Appends one line, with one write, so that probes don't mix theirs.
    void note(std::string_view event) const {
        const std::string line = std::format("{} {}\n", ::getpid(), event);
        const std::filesystem::path events = dir_ / "events";
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): open() is variadic
        const int fd = ::open(events.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        const ks::ipc::Fd out{fd};
        if (::write(out.get(), line.data(), line.size()) < 0) {
            std::_Exit(4);
        }
    }

    void write_report(const std::string& fds) const {
        std::string text = std::format("pid {}\npgid {}\n", ::getpid(), ::getpgrp()) + fds;
        for (const std::string& arg : args_) {
            text += std::format("arg {}\n", hex(arg));
        }
        text += "end\n";
        const std::filesystem::path temporary = dir_ / std::format("report.{}", ::getpid());
        std::ofstream{temporary} << text;
        std::error_code ignored;
        std::filesystem::rename(temporary, dir_ / "report", ignored);
    }

    [[nodiscard]] std::optional<std::string> option(std::string_view name) const {
        for (std::size_t i = 0; i + 1 < args_.size(); ++i) {
            if (args_[i] == name) {
                return args_[i + 1];
            }
        }
        return std::nullopt;
    }

    /// Writes one line into the log segment it was given, if it was.
    void write_log() const {
        const std::optional<std::string> value = option("--log-fd");
        int fd = -1;
        if (!value ||
            std::from_chars(std::to_address(value->begin()), std::to_address(value->end()), fd)
                    .ec != std::errc{}) {
            return;
        }
        std::expected<ks::ipc::Region, ks::ipc::MapFailure> region = ks::ipc::Region::map(
            fd, ks::ipc::SegmentKind::Log, ks::ipc::kLogLayoutVersion, ks::ipc::Access::ReadWrite);
        if (!region) {
            return;
        }
        if (auto* const segment = region->at<ks::ipc::LogSegment>(ks::ipc::kSegmentHeaderSize)) {
            ks::ipc::LogWriter log{*segment};
            log.write(ks::ipc::LogLevel::Info, std::format("the probe {} was here", ::getpid()));
        }
    }

    static bool send(ks::ipc::Connection& connection, const Message& message) {
        const std::expected<ks::ipc::Frame, ks::ipc::MessageError> frame = ks::ipc::encode(message);
        return frame && connection.send(*frame, {}) && connection.flush();
    }

    /// Connects, says Hello and AttachUi, and answers what comes, as `mode`
    /// says.
    [[nodiscard]] int serve(const std::string& mode) const {
        std::expected<ks::ipc::Fd, std::error_code> socket =
            ks::ipc::connect_to_supervisor(option("--runtime-dir").value_or(""), ::geteuid());
        if (!socket) {
            note("refused " + socket.error().message());
            return kFailed;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): fcntl() is variadic
        if (::fcntl(socket->get(), F_SETFL, O_NONBLOCK) != 0) {
            return kFailed;
        }
        ks::ipc::Connection connection{std::move(*socket)};
        if (!send(connection, {.request_id = 1, .body = msg::Hello{"ks-ui-probe"}}) ||
            !send(connection, {.request_id = 2, .body = msg::AttachUi{}})) {
            return kFailed;
        }
        std::vector<std::uint32_t> unanswered;
        for (;;) {
            if (mode == "pong-on-cue" && cued()) {
                for (const std::uint32_t id : std::exchange(unanswered, {})) {
                    pong(connection, id);
                }
            }
            auto received = connection.receive();
            if (!received) {
                return lost(mode);
            }
            if (!*received) {
                pollfd ready{.fd = connection.socket(), .events = POLLIN, .revents = 0};
                static_cast<void>(::poll(&ready, 1, 10));
                continue;
            }
            const std::expected<Message, ks::ipc::MessageError> message =
                ks::ipc::decode((*received)->frame);
            if (!message) {
                note("refused a message that doesn't decode");
                return kFailed;
            }
            if (const std::optional<int> status = answer(connection, *message, mode, unanswered)) {
                return *status;
            }
        }
    }

    /// Answers `message`, as `mode` says. The exit status, if that's the end.
    [[nodiscard]] std::optional<int> answer(ks::ipc::Connection& connection, const Message& message,
                                            const std::string& mode,
                                            std::vector<std::uint32_t>& unanswered) const {
        const std::uint32_t id = message.request_id;
        if (std::holds_alternative<msg::UiAttached>(message.body)) {
            note("attached");
        } else if (const auto* const error = std::get_if<msg::Error>(&message.body)) {
            note("refused " + error->text);
            return kFailed;
        } else if (std::holds_alternative<msg::Ping>(message.body)) {
            note("ping");
            if (mode == "late-pong") {
                std::this_thread::sleep_for(std::chrono::milliseconds{1'500});
            }
            if (mode == "pong-on-cue") {
                unanswered.push_back(id);
            } else if (mode != "no-pong") {
                pong(connection, id);
            }
        } else if (const auto* const show = std::get_if<msg::ShowUi>(&message.body)) {
            note("show " + show->token);
            static_cast<void>(send(connection, {.request_id = id, .body = msg::UiShown{}}));
        } else if (std::holds_alternative<msg::Stop>(message.body)) {
            note("stop");
            if (mode != "ignore-stop") {
                static_cast<void>(send(connection, {.request_id = id, .body = msg::Done{}}));
                return 0;
            }
        }
        return std::nullopt;
    }

    /// The connection has gone. The exit status, unless `mode` is to stay.
    [[nodiscard]] int lost(std::string_view mode) const {
        note("lost");
        while (mode == "ignore-stop") {
            ::pause();
        }
        return 0;
    }

    void pong(ks::ipc::Connection& connection, std::uint32_t id) const {
        if (send(connection, {.request_id = id, .body = msg::Pong{}})) {
            note("pong");
        }
    }

    std::filesystem::path dir_;
    std::vector<std::string> args_;
    sigset_t sigterm_{};
};

} // namespace

int main(int argc, char** argv) {
    // Listed first, before the probe opens anything.
    const std::string fds = descriptors();
    ::alarm(120);
    try {
        // NOLINTNEXTLINE(concurrency-mt-unsafe): there's no other thread
        const char* const dir = std::getenv("KS_UI_PROBE_DIR");
        if (dir == nullptr) {
            return kFailed;
        }
        std::vector<std::string> args;
        for (const char* const argument :
             std::span{argv, static_cast<std::size_t>(argc)}.subspan(1)) {
            args.emplace_back(argument);
        }
        return Probe{dir, std::move(args)}.run(fds);
    } catch (...) {
        return 5;
    }
}
