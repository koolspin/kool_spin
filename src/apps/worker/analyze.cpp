// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/worker_app/analyze.h>

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>
#include <ks/worker_app/read.h>

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <span>

namespace ks::worker_app {

// A stub until specs/analysis-job/spec.md's tests are approved.
std::expected<AnalyzeResult, ReadFailure> analyze_file(std::unique_ptr<decode::Source> /*file*/,
                                                       std::span<std::byte> /*segment*/,
                                                       const std::function<bool()>& /*stopping*/) {
    return std::unexpected{
        ReadFailure{.code = ipc::ErrorCode::Refused, .text = "analyze_file() isn't written yet"}};
}

} // namespace ks::worker_app
