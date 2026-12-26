// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::client: the messages that next_event() hands out, from when
/// they arrive (specs/ui-process/spec.md requirement 22).

#include <ks/ipc/messages.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

namespace ks::client {

/// Keeps nothing until the session makes a request that doesn't wait, or asks
/// for an event: ks-play and ks-library never do.
class EventQueue {
public:
    /// True for what the supervisor sends by itself, whatever its request ID.
    [[nodiscard]] static bool from_supervisor(const ipc::Message& message) noexcept {
        return std::holds_alternative<ipc::msg::Ping>(message.body) ||
               std::holds_alternative<ipc::msg::ShowUi>(message.body) ||
               std::holds_alternative<ipc::msg::Stop>(message.body) ||
               (message.request_id == 0 &&
                std::holds_alternative<ipc::msg::DeckFiles>(message.body));
    }

    void enable() noexcept { enabled_ = true; }
    /// From now on, DecodeEnded is an event too.
    void take_decode_ended() noexcept { decode_ended_ = true; }

    /// The request with ID `id` is on its way, and its answer is an event.
    void sent(std::uint32_t id) {
        enable();
        waiting_.push_back(id);
    }
    /// It couldn't be sent.
    void forget(std::uint32_t id) { std::erase(waiting_, id); }

    /// Keeps `message` if it's an event. Returns whether it was: if not,
    /// `message` is as it was.
    bool offer(ipc::Message& message) {
        if (!enabled_ || !is_event(message)) {
            return false;
        }
        queue_.push_back(std::move(message));
        return true;
    }

    /// The oldest event kept, removed from the queue.
    std::optional<ipc::Message> take() {
        if (queue_.empty()) {
            return std::nullopt;
        }
        ipc::Message first = std::move(queue_.front());
        queue_.pop_front();
        return first;
    }

    void clear() noexcept {
        queue_.clear();
        waiting_.clear();
    }

private:
    bool is_event(const ipc::Message& message) {
        if (from_supervisor(message)) {
            return true;
        }
        if (message.request_id == 0) {
            return decode_ended_ && std::holds_alternative<ipc::msg::DecodeEnded>(message.body);
        }
        const auto found = std::ranges::find(waiting_, message.request_id);
        if (found == waiting_.end()) {
            return false;
        }
        waiting_.erase(found);
        return true;
    }

    bool enabled_ = false;
    bool decode_ended_ = false;
    std::vector<std::uint32_t> waiting_;
    std::deque<ipc::Message> queue_;
};

} // namespace ks::client
