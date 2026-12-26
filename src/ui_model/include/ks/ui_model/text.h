// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Numbers as the window shows them (specs/ui-process/spec.md requirement 23).
/// Each takes any value, NaN and infinities included: the engine's state is
/// read from shared memory.

#include <ks/client/snapshot.h>

#include <string>
#include <string_view>

namespace ks::ui_model {

/// What stands for a time that isn't known.
inline constexpr std::string_view kNoTime = "-:--.-";

/// A time as minutes, seconds, and tenths, cut, not rounded: `3:05.2`, or
/// `-:--.-` if it isn't finite, is negative, or is 100 hours or more.
[[nodiscard]] std::string time_text(double seconds);

/// A rate as its distance from the track's own speed, in percent, with a sign
/// and one decimal: `+0.0 %` for 1, `-1.2 %` for 0.988. `? %` if it isn't
/// finite, or is beyond ipc::kMaxDeckRate either way.
[[nodiscard]] std::string rate_text(double rate);

/// The output's state and sample rate: `Output: playing, 44100 Hz`, with
/// `stopped`, `no device` (freewheeling), or `starting` (attaching) for the
/// other states, and without the rate if it's 0. Empty if the engine has
/// published nothing yet (a heartbeat of 0).
[[nodiscard]] std::string output_text(const client::EngineInfo& engine);

} // namespace ks::ui_model
