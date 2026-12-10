// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks-library: text made safe to print on one line.

#include <string>
#include <string_view>

namespace ks::library_app {

/// `text` on one line: control characters and DEL as `\xNN`, so every message,
/// and every value, is one line (specs/library-core/spec.md requirement 25;
/// specs/library-jobs/spec.md requirement 19).
[[nodiscard]] std::string one_line(std::string_view text);

} // namespace ks::library_app
