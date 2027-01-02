// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Every colour the window uses (specs/waveforms/spec.md requirement 15). The
/// waveforms' shader and the QML take theirs from here, so changing one is a
/// change to one line.

#include <cstdint>

namespace ks::ui_model {

/// An opaque colour, in sRGB.
struct Color {
    std::uint8_t red = 0;
    std::uint8_t green = 0;
    std::uint8_t blue = 0;

    friend bool operator==(const Color&, const Color&) = default;
};

/// The colour written as `0xRRGGBB`.
[[nodiscard]] constexpr Color rgb(std::uint32_t code) noexcept {
    return Color{.red = static_cast<std::uint8_t>((code >> 16U) & 0xFFU),
                 .green = static_cast<std::uint8_t>((code >> 8U) & 0xFFU),
                 .blue = static_cast<std::uint8_t>(code & 0xFFU)};
}

// ---- The waveforms -----------------------------------------------------------------

/// The bands, each drawn over the one before.
inline constexpr Color kLowBandColor = rgb(0x2861F2);
inline constexpr Color kMidBandColor = rgb(0xFA992E);
inline constexpr Color kHighBandColor = rgb(0xFAF7EB);
/// Behind the waveforms.
inline constexpr Color kRowColor = rgb(0x101014);
/// The line under each row.
inline constexpr Color kRowEdgeColor = rgb(0x33333A);
/// The beat grid's lines.
inline constexpr Color kGridLineColor = rgb(0x6E6E78);
/// The lines at a track's start and its end.
inline constexpr Color kTrackEdgeColor = rgb(0x8A8A94);
/// In a deck's row, and the position's line in its overview.
inline constexpr Color kPlayheadColor = rgb(0xFF4040);
/// The cue point's line.
inline constexpr Color kCuePointColor = rgb(0x3CE06E);

// ---- The rest of the window --------------------------------------------------------

inline constexpr Color kWindowColor = rgb(0x101014);
/// Behind a deck's panel, and the mixer.
inline constexpr Color kPanelColor = rgb(0x1C1C22);
inline constexpr Color kTextColor = rgb(0xE6E6EA);
/// Labels, and what stands in for a waveform.
inline constexpr Color kDimTextColor = rgb(0x8A8A94);
/// The session's line.
inline constexpr Color kWarningTextColor = rgb(0xFFB454);

inline constexpr Color kButtonColor = rgb(0x33333D);
/// While the hand is on it.
inline constexpr Color kHeldButtonColor = rgb(0x50505E);
/// While what it turns on is on.
inline constexpr Color kLitButtonColor = rgb(0xFA992E);
inline constexpr Color kLitButtonTextColor = rgb(0x101014);
/// What a slider's handle runs in, and the mark at its centre.
inline constexpr Color kGrooveColor = rgb(0x50505E);
inline constexpr Color kHandleColor = rgb(0xB4B4BE);
/// While the hand is on it.
inline constexpr Color kHeldHandleColor = rgb(0xFA992E);
/// The main output's meter: its bars up to kMeterLoudDb, from there to the
/// limiter's ceiling, and above it, which is the lit LIMIT's colour too.
inline constexpr Color kMeterColor = rgb(0x35C46A);
inline constexpr Color kMeterLoudColor = rgb(0xF2B632);
inline constexpr Color kMeterOverColor = rgb(0xFF4040);
/// Where a bar has nothing to show, and LIMIT unlit.
inline constexpr Color kMeterEmptyColor = rgb(0x26262D);
/// The ceiling's line.
inline constexpr Color kMeterCeilingColor = rgb(0xE6E6EA);
/// Around the control that has the keys.
inline constexpr Color kFocusColor = rgb(0xE6E6EA);

} // namespace ks::ui_model
