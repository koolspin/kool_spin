// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks-library: when kool_spin has stopped answering
/// (specs/library-jobs/spec.md requirement 21; specs/scanner/spec.md
/// requirement 23). `ks-library read` and `ks-library scan` both decide it
/// here, so they decide it the same way: no answer for 10 s, then no Pong
/// within 5 s.

#include <chrono>
#include <optional>
#include <string>

namespace ks::client {
class Session;
struct Error;
} // namespace ks::client

namespace ks::library_app {

/// How long without an answer before kool_spin is asked whether it's still
/// there, and how long it has to say so.
inline constexpr std::chrono::seconds kQuietTime{10};
inline constexpr std::chrono::seconds kPongTime{5};

/// The line for a connection that's lost, with the session's error.
[[nodiscard]] std::string lost_line(const client::Error& error);

/// Watches how long kool_spin has been quiet while answers are owed.
class Answering {
public:
    using Clock = std::chrono::steady_clock;

    explicit Answering(Clock::time_point now) noexcept : last_{now} {}

    /// An answer came, or the first is now owed: the quiet starts again.
    void heard(Clock::time_point now) noexcept { last_ = now; }

    /// After next_read() ran out of time at `now`: once kool_spin has been
    /// quiet for kQuietTime, asks it for a Pong. Nothing if it's still there
    /// (and the quiet starts again), or why it isn't, in one line without a
    /// prefix.
    [[nodiscard]] std::optional<std::string> check(client::Session& session, Clock::time_point now);

private:
    Clock::time_point last_;
};

} // namespace ks::library_app
