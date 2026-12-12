// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/report.h>

#include <ks/decode/decoder.h>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace ks::hash_check_app {

// Stubs, until the spec's acceptance tests are approved.

PacketDigest digest_of(std::span<const std::byte> /*payload*/) {
    return {};
}

std::string where_differ(std::span<const PacketDigest> /*before*/,
                         std::span<const PacketDigest> /*after*/) {
    return {};
}

std::string_view reason_name(decode::RefusalReason /*reason*/) {
    return {};
}

} // namespace ks::hash_check_app
