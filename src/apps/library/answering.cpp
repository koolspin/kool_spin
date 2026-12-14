// SPDX-License-Identifier: GPL-3.0-or-later
#include "answering.h"

#include <ks/client/session.h>

#include <optional>
#include <string>

namespace ks::library_app {

std::string lost_line(const client::Error& error) {
    return "lost the connection to kool_spin: " + error.text;
}

std::optional<std::string> Answering::check(client::Session& session, Clock::time_point now) {
    if (now - last_ < kQuietTime) {
        return std::nullopt;
    }
    // Its queue can take as long as it likes, but not its Pong.
    const client::Result<void> pong = session.ping(kPongTime);
    if (pong) {
        last_ = Clock::now();
        return std::nullopt;
    }
    return pong.error().kind == client::ErrorKind::Timeout
               ? std::string{"kool_spin has stopped answering"}
               : lost_line(pong.error());
}

} // namespace ks::library_app
