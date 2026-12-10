// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::client: the ReadFiles a session has sent, and the answers it
/// has received and not yet handed out (specs/library-jobs/spec.md
/// requirement 16).

#include <ks/client/session.h>
#include <ks/ipc/messages.h>

#include <cstdint>
#include <deque>
#include <expected>
#include <optional>
#include <set>
#include <utility>
#include <variant>

namespace ks::client {

class ReadQueue {
public:
    /// A ReadFile was sent with request ID `id`.
    void sent(std::uint32_t id) { waiting_.insert(id); }

    /// Takes `message` if it answers a ReadFile that waits for its answer: a
    /// FileRead, or an Error, with its request ID. Returns whether it did;
    /// anything else is left alone.
    bool offer(ipc::Message& message) {
        auto* const read = std::get_if<ipc::msg::FileRead>(&message.body);
        auto* const error = std::get_if<ipc::msg::Error>(&message.body);
        if ((read == nullptr && error == nullptr) || waiting_.erase(message.request_id) == 0) {
            return false;
        }
        ReadAnswer answer{.request_id = message.request_id, .result = {}};
        if (read != nullptr) {
            answer.result = std::move(*read);
        } else {
            answer.result = std::unexpected{std::move(*error)};
        }
        answers_.push_back(std::move(answer));
        return true;
    }

    /// The oldest answer kept, removed from the queue.
    std::optional<ReadAnswer> take() {
        if (answers_.empty()) {
            return std::nullopt;
        }
        ReadAnswer first = std::move(answers_.front());
        answers_.pop_front();
        return first;
    }

    /// Forgets everything.
    void clear() noexcept {
        waiting_.clear();
        answers_.clear();
    }

    /// True if a ReadFile waits for its answer.
    [[nodiscard]] bool owed() const noexcept { return !waiting_.empty(); }

private:
    std::set<std::uint32_t> waiting_;
    std::deque<ReadAnswer> answers_;
};

} // namespace ks::client
