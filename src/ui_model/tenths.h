// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The two halves of time_text(), for a time worked out from others as they're
/// shown. Defined in text.cpp.

#include <cstdint>
#include <optional>
#include <string>

namespace ks::ui_model {

/// The tenths of a second that time_text() shows for `seconds`. Nothing for a
/// time that it doesn't show.
[[nodiscard]] std::optional<std::uint64_t> shown_tenths(double seconds) noexcept;

/// `tenths` as minutes, seconds, and tenths.
[[nodiscard]] std::string tenths_text(std::uint64_t tenths);

} // namespace ks::ui_model
