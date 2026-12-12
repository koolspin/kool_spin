// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/decode/end_tags.h>

#include <ks/decode/decoder.h>

#include <cstdint>
#include <expected>

namespace ks::decode {

// Stub (specs/hash-check/spec.md requirement 2): read_identity() still uses
// its own copy.
std::expected<std::uint64_t, int> audio_end(Source& /*source*/, std::uint64_t size) {
    return size;
}

} // namespace ks::decode
