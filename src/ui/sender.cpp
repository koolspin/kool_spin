// SPDX-License-Identifier: GPL-3.0-or-later

#include "sender.h"

#include <ks/client/command.h>
#include <ks/client/controls.h>
#include <ks/client/session.h>
#include <ks/ui_model/session_line.h>
#include <ks/ui_model/transport.h>

#include <cstdint>
#include <format>
#include <memory>
#include <string_view>
#include <utility>

namespace ks::ui {

void Sender::use(std::shared_ptr<client::Controls> controls) noexcept {
    controls_ = std::move(controls);
}

void Sender::press(const ui_model::Commands& commands, std::string_view what, const Sent& sent) {
    if (!controls_ || commands.empty()) {
        return;
    }
    line_->request_sent();
    std::uint64_t last = 0;
    for (const client::Command& command : commands) {
        const auto sequence = controls_->send(command);
        if (!sequence) {
            line_->request_failed(std::format("Can't {}: {}", what, sequence.error().text));
            return;
        }
        last = *sequence;
    }
    sent(last, ui_model::Clock::now());
}

void Sender::send(const client::Command& command, const Sent& sent) {
    if (!controls_) {
        return;
    }
    if (const auto sequence = controls_->send(command)) {
        sent(*sequence, ui_model::Clock::now());
    }
}

} // namespace ks::ui
