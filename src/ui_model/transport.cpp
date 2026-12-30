// SPDX-License-Identifier: GPL-3.0-or-later
// Stubs: specs/deck-views/plan.md has them written.

#include <ks/ui_model/transport.h>

#include <ks/client/snapshot.h>
#include <ks/ui_model/session_line.h>

#include <cstdint>

// NOLINTBEGIN(readability-convert-member-functions-to-static): stubs
namespace ks::ui_model {

Transport::Transport(std::uint32_t deck) noexcept : deck_{deck} {}

void Transport::update(const client::DeckInfo& /*deck*/, std::uint64_t /*read*/,
                       Clock::time_point /*now*/) {}
void Transport::sent(std::uint64_t /*sequence*/, Clock::time_point /*now*/) noexcept {}
void Transport::lose() noexcept {}

Commands Transport::press_cue() {
    return {};
}
Commands Transport::release_cue() {
    return {};
}
Commands Transport::press_play() {
    return {};
}
Commands Transport::press_nudge(Nudge /*nudge*/, bool /*fast*/) {
    return {};
}
Commands Transport::release_nudge(Nudge /*nudge*/) {
    return {};
}
Commands Transport::set_tempo(double /*rate*/) {
    return {};
}
Commands Transport::release_all() {
    return {};
}

double Transport::tempo() const noexcept {
    return 0.0;
}
bool Transport::cue_lit() const noexcept {
    return false;
}
bool Transport::play_lit() const noexcept {
    return false;
}

} // namespace ks::ui_model
// NOLINTEND(readability-convert-member-functions-to-static)
