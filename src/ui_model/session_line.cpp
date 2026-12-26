// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/session_line.h>

#include <ks/client/snapshot.h>

#include <cstdint>
#include <string>
#include <utility>

// Stubs, until specs/ui-process/spec.md is built.

namespace ks::ui_model {

void SessionLine::set_link(Link link) noexcept {
    link_ = link;
}

void SessionLine::beat(std::uint64_t heartbeat, Clock::time_point now) noexcept {
    heartbeat_ = heartbeat;
    changed_ = now;
}

bool SessionLine::engine_alive(Clock::time_point /*now*/) const noexcept {
    return false;
}

void SessionLine::request_sent() noexcept {
    failure_.clear();
}

void SessionLine::request_failed(std::string text) {
    failure_ = std::move(text);
}

std::string SessionLine::text(Clock::time_point /*now*/) const {
    return {};
}

CloseDecision close_decision(Link /*link*/, bool /*engine_alive*/,
                             const client::Snapshot& /*snapshot*/) {
    return {};
}

} // namespace ks::ui_model
