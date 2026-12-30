// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::ui: sends what the window's controls ask for
/// (specs/deck-views/spec.md requirement 24). It never waits.

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/transport.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

namespace ks::ui {

class Sender {
public:
    /// Hears the last command's sequence number, and when it was sent.
    using Sent = std::function<void(std::uint64_t sequence, ui_model::Clock::time_point now)>;

    /// `line` says why a button's commands couldn't be sent. It must outlive this.
    explicit Sender(ui_model::SessionLine& line) noexcept : line_{&line} {}

    /// Sends through the ring of `controls` from now on.
    void use(std::shared_ptr<client::Controls> controls) noexcept;

    /// A button's commands, in order. Stops at the first that can't be sent, and
    /// the session's line then says `Can't <what>: ` and why. `sent` is called
    /// only if there were any, and all of them went.
    void press(const ui_model::Commands& commands, std::string_view what, const Sent& sent);

    /// A slider's value. If it can't be sent, nothing says so: it's tried again
    /// with the next frame. `sent` is called if it went.
    void send(const client::Command& command, const Sent& sent);

private:
    std::shared_ptr<client::Controls> controls_;
    ui_model::SessionLine* line_;
};

} // namespace ks::ui
