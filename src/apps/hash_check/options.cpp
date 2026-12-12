// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/hash_check_app/options.h>

#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace ks::hash_check_app {

// Stubs, until the spec's acceptance tests are approved.

std::expected<Invocation, std::string> parse_args(std::span<const std::string_view> /*args*/) {
    return std::unexpected{std::string{"not built yet"}};
}

std::string usage() {
    return {};
}

} // namespace ks::hash_check_app
