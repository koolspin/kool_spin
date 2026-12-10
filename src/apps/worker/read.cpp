// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/worker_app/read.h>

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>

#include <expected>
#include <functional>
#include <memory>

namespace ks::worker_app {

// A stub until specs/library-jobs/spec.md's tests are approved.
std::expected<ReadResult, ReadFailure> read_file(std::unique_ptr<decode::Source> audio,
                                                 std::unique_ptr<decode::Source> tags,
                                                 const std::function<bool()>& stopping) {
    audio.reset();
    tags.reset();
    static_cast<void>(stopping);
    return std::unexpected{
        ReadFailure{.code = ipc::ErrorCode::NotSupported, .text = "not written yet"}};
}

} // namespace ks::worker_app
