// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/playhead.h>

#include <ks/client/snapshot.h>

#include <chrono>
#include <optional>

namespace ks::ui_model {

// Stubs, until step 4 is built.

std::optional<Audible> audible(const client::DeckInfo& /*deck*/,
                               HostClock::time_point /*shown*/) noexcept {
    return std::nullopt;
}

std::optional<double> Playhead::advance(const client::DeckInfo& /*deck*/,
                                        HostClock::time_point /*shown*/) noexcept {
    last_.reset();
    return std::nullopt;
}

HostClock::time_point FrameClock::next(HostClock::time_point drawn,
                                       std::chrono::nanoseconds /*interval*/,
                                       std::chrono::nanoseconds /*delay*/) noexcept {
    last_ = drawn;
    return drawn;
}

} // namespace ks::ui_model
