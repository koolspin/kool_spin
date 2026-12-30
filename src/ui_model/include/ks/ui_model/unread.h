// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// What was sent counts as done until the engine has read it
/// (specs/deck-views/spec.md requirement 22).

#include <ks/ui_model/session_line.h>

#include <chrono>
#include <cstdint>
#include <optional>

namespace ks::ui_model {

/// How long a command that the engine hasn't read counts as done.
inline constexpr std::chrono::milliseconds kUnreadFor{500};

/// The last value sent for one thing, for as long as it counts instead of the
/// engine's.
template <typename Value>
class Unread {
public:
    /// `value` was sent at `now`, with this number. It replaces the one before.
    void sent(const Value& value, std::uint64_t sequence, Clock::time_point now) noexcept {
        value_ = value;
        sequence_ = sequence;
        sent_at_ = now;
    }

    /// The last sequence number that the engine has read from our ring, at
    /// `now`. Forgets the value if that covers it, or if it's too old.
    void update(std::uint64_t read, Clock::time_point now) noexcept {
        if (read >= sequence_ || now - sent_at_ >= kUnreadFor) {
            value_.reset();
        }
    }

    void forget() noexcept { value_.reset(); }

    /// Nothing once the engine's value counts again.
    [[nodiscard]] const std::optional<Value>& value() const noexcept { return value_; }

private:
    std::optional<Value> value_;
    std::uint64_t sequence_ = 0;
    Clock::time_point sent_at_;
};

} // namespace ks::ui_model
