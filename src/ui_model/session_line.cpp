// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/session_line.h>

#include <ks/client/snapshot.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace ks::ui_model {

void SessionLine::set_link(Link link) noexcept {
    link_ = link;
    if (link == Link::Connected) {
        // Another engine, or this one again: its heartbeat starts afresh.
        heartbeat_ = 0;
        changed_.reset();
        failure_.clear();
    }
}

void SessionLine::beat(std::uint64_t heartbeat, Clock::time_point now) noexcept {
    if (heartbeat != heartbeat_) {
        heartbeat_ = heartbeat;
        changed_ = now;
    }
}

bool SessionLine::engine_alive(Clock::time_point now) const noexcept {
    return changed_ && now - *changed_ < kEngineGoneAfter;
}

void SessionLine::request_sent() noexcept {
    failure_.clear();
}

void SessionLine::request_failed(std::string text) {
    failure_ = std::move(text);
}

std::string SessionLine::text(Clock::time_point now) const {
    switch (link_) {
    case Link::Never:
        return "Connecting to kool_spin…";
    case Link::Lost:
        return engine_alive(now) ? "kool_spin has crashed. The music plays on, and play and pause "
                                   "still work, but nothing can be loaded. Starting kool_spin "
                                   "again stops the music."
                                 : "kool_spin has stopped. Start it again.";
    case Link::Connected:
        break;
    }
    return failure_;
}

CloseDecision close_decision(Link link, bool engine_alive, const client::Snapshot& snapshot) {
    if (link == Link::Never || (link == Link::Lost && !engine_alive)) {
        return CloseDecision{.ask = false, .then = Closing::Quit};
    }
    const bool playing = std::ranges::any_of(
        snapshot.decks, [](const client::DeckInfo& deck) { return deck.loaded && deck.playing; });
    return CloseDecision{.ask = playing,
                         .then =
                             link == Link::Connected ? Closing::StopSession : Closing::PauseDecks};
}

} // namespace ks::ui_model
