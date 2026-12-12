// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/shapes.h>

#include <ks/decode/decoder.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ks::hash_check_app {

// Stubs, until the spec's acceptance tests are approved.

std::string_view shape_name(Shape /*shape*/) {
    return {};
}

std::vector<Shape> find_shapes(decode::Source& /*file*/, std::uint64_t /*size*/,
                               const PacketFacts& /*packets*/) {
    return {};
}

} // namespace ks::hash_check_app
