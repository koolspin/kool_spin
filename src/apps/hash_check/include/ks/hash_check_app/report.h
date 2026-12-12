// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What ks-hash-check reports about a file (specs/hash-check/spec.md
/// requirements 11 and 12): where two readings of its packets differ, and the
/// names it prints.

#include <ks/decode/decoder.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ks::hash_check_app {

/// One packet, as compared: its size and the XXH3-64 of its bytes.
struct PacketDigest {
    std::uint64_t size = 0;
    std::uint64_t hash = 0;

    friend bool operator==(const PacketDigest&, const PacketDigest&) = default;
};

/// The digest of a packet's bytes.
[[nodiscard]] PacketDigest digest_of(std::span<const std::byte> payload);

/// Where `after` differs from `before` (requirement 11): `count` if they
/// have different numbers of packets; otherwise `first`, `last`, and
/// `middle`, those that apply, joined by spaces, then `(<k> of <n>)`, where
/// `k` packets of `n` differ. `none (0 of <n>)` if no packet differs.
[[nodiscard]] std::string where_differ(std::span<const PacketDigest> before,
                                       std::span<const PacketDigest> after);

/// A refusal reason's name in the summary (requirement 12): the
/// enumerator's name in lower case, with a hyphen between words, such as
/// `no-audio`.
[[nodiscard]] std::string_view reason_name(decode::RefusalReason reason);

} // namespace ks::hash_check_app
