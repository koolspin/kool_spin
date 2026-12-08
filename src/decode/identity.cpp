// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/decode/identity.h>

#include <ks/decode/decoder.h>

#include <expected>
#include <functional>
#include <memory>

namespace ks::decode {

std::expected<AudioIdentity, IdentityFailure>
read_identity(std::unique_ptr<Source> /*source*/, const std::function<bool()>& /*stopping*/) {
    // Stub (specs/read-job/spec.md): refuses everything until it's built.
    return std::unexpected{IdentityFailure{
        Refusal{.reason = RefusalReason::Unreadable, .text = "read_identity() isn't built yet"}}};
}

} // namespace ks::decode
