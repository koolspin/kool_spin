// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::library: helpers that the music folders' commands and the
/// scan share.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ks::library::detail {

/// `text` fit for a one-line message: control characters and bytes that
/// aren't valid UTF-8 become `\xNN`.
[[nodiscard]] std::string printable(std::string_view text);

/// The stored paths a music folder named as `path` may have, in the order
/// to try them (specs/library-core/spec.md requirement 21): the path as
/// given, lexically normal; then, if it exists and differs, its canonical
/// path.
[[nodiscard]] std::vector<std::string> folder_candidates(const std::filesystem::path& path);

} // namespace ks::library::detail
