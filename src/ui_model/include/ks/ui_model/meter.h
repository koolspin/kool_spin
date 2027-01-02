// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The main output's meter, as the window shows it (specs/level-meter/spec.md
/// requirements 12 to 16).

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ui_model/session_line.h>

#include <chrono>
#include <cstdint>
#include <optional>

namespace ks::ui_model {

/// The scale's ends, in dBFS.
inline constexpr double kMeterLowDb = -36.0;
inline constexpr double kMeterHighDb = 6.0;
/// Where a bar's colour changes from kMeterColor to kMeterLoudColor. At
/// ipc::kOutputCeilingDb, it changes to kMeterOverColor.
inline constexpr double kMeterLoudDb = -6.0;

/// How long LIMIT stays lit once the limiter has let go.
inline constexpr std::chrono::seconds kLimitHold{1};

/// How far along the scale `db` is, from 0 at kMeterLowDb to 1 at kMeterHighDb:
/// 0 below it, and for NaN, and 1 above it.
[[nodiscard]] double meter_part_of_db(double db) noexcept;

/// The same for a level, a gain: 0 for one that isn't above 0.
[[nodiscard]] double meter_part(double level) noexcept;

class Meter {
public:
    /// What the engine says, read at `now`, while it's alive.
    void follow(const client::MeterInfo& meters, Clock::time_point now) noexcept;
    /// The engine has gone, or another one is about to be followed: shows
    /// nothing, and forgets the count.
    void lose() noexcept;

    /// How much of each bar is filled, from 0 to 1.
    [[nodiscard]] double left() const noexcept { return left_; }
    [[nodiscard]] double right() const noexcept { return right_; }
    /// Whether LIMIT is lit at `now`.
    [[nodiscard]] bool limiting(Clock::time_point now) const noexcept;

private:
    double left_ = 0.0;
    double right_ = 0.0;
    /// The limited frames read last; none before the first read.
    std::optional<std::uint64_t> limited_frames_;
    /// When they were last seen to have grown.
    std::optional<Clock::time_point> grown_;
};

} // namespace ks::ui_model
