// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// Private to ks::client: the AnalyzeFiles a session has sent, and the
/// answers it has received and not yet handed out, with their segments
/// (specs/analysis-job/spec.md requirement 26).

#include <ks/client/session.h>
#include <ks/ipc/fd.h>
#include <ks/ipc/messages.h>

#include <cstdint>
#include <deque>
#include <expected>
#include <optional>
#include <set>
#include <utility>
#include <variant>
#include <vector>

namespace ks::client {

class AnalysisQueue {
public:
    /// An AnalyzeFile was sent with request ID `id`.
    void sent(std::uint32_t id) { waiting_.insert(id); }

    /// Takes `message`, with its descriptors `fds`, if it answers an
    /// AnalyzeFile that waits for its answer: a FileAnalyzed with its
    /// segment, or an Error, with its request ID. Returns whether it did;
    /// anything else is left alone. The protocol gives a FileAnalyzed exactly
    /// one descriptor.
    bool offer(ipc::Message& message, std::vector<ipc::Fd>& fds) {
        auto* const analyzed = std::get_if<ipc::msg::FileAnalyzed>(&message.body);
        auto* const error = std::get_if<ipc::msg::Error>(&message.body);
        if ((analyzed == nullptr && error == nullptr) || (analyzed != nullptr && fds.size() != 1) ||
            waiting_.erase(message.request_id) == 0) {
            return false;
        }
        AnalysisAnswer answer{.request_id = message.request_id, .result = {}};
        if (analyzed != nullptr) {
            answer.result =
                AnalyzedFile{.analysis = analyzed->analysis, .segment = std::move(fds.front())};
        } else {
            answer.result = std::unexpected{std::move(*error)};
        }
        answers_.push_back(std::move(answer));
        return true;
    }

    /// The oldest answer kept, removed from the queue.
    std::optional<AnalysisAnswer> take() {
        if (answers_.empty()) {
            return std::nullopt;
        }
        AnalysisAnswer first = std::move(answers_.front());
        answers_.pop_front();
        return first;
    }

    /// Forgets everything.
    void clear() noexcept {
        waiting_.clear();
        answers_.clear();
    }

    /// True if an AnalyzeFile waits for its answer.
    [[nodiscard]] bool owed() const noexcept { return !waiting_.empty(); }

private:
    std::set<std::uint32_t> waiting_;
    std::deque<AnalysisAnswer> answers_;
};

} // namespace ks::client
