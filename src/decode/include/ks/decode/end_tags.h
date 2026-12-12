// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Where a file's audio ends: before the tags at its end, which FFmpeg would
/// otherwise put in the last packet (specs/read-job/spec.md requirement 3,
/// specs/hash-check/spec.md requirement 2). read_identity() hashes the file
/// as if it ended there.

#include <ks/decode/decoder.h>

#include <cstdint>
#include <expected>

namespace ks::decode {

/// The offset where the audio of `source`, a file of `size` bytes, ends:
/// before an ID3v1 tag at its end (the last 128 bytes, if they begin "TAG"),
/// and before an APEv2 tag whose footer ends there or at the end of the
/// file, with its header if it has one. `size` if there are neither. Never
/// reads before 0 or at or past `size`, and never returns more than `size`.
/// The source's error if a read fails.
[[nodiscard]] std::expected<std::uint64_t, int> audio_end(Source& source, std::uint64_t size);

} // namespace ks::decode
