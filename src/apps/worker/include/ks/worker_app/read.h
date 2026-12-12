// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The read job's work, without its process (specs/read-job/spec.md
/// requirement 17; specs/library-jobs/spec.md requirement 12): from two
/// sources for one file to the FileRead or the Error that answers for it, so
/// that a test can give it sources that fail.

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>

namespace ks::worker_app {

/// A file that was read.
struct ReadResult {
    ipc::msg::FileRead file;
    /// How many packets were hashed, for the log.
    std::uint64_t packets = 0;
};

/// A file that wasn't.
struct ReadFailure {
    /// Refused if the file is at fault: it isn't a regular file, or an audio
    /// file that read_identity() reads. Unavailable if reading it failed, as
    /// when its drive is unplugged, which says nothing about the file.
    ipc::ErrorCode code = ipc::ErrorCode::Refused;
    /// Why, in one line. For Unavailable, it starts with
    /// "can't read the file now: ".
    std::string text;
};

/// The failure for a file that couldn't be read because of `error`, an errno
/// value: Unavailable.
[[nodiscard]] ReadFailure cant_read_now(int error);

/// Reads a file's identity through `audio`, then its tags through `tags`,
/// another source for the same file. It's Unavailable if any read or size of
/// either returned an error other than EINVAL, which FdSource gives for
/// something that isn't a regular file, even if FFmpeg or TagLib made do
/// without it. Calls `stopping()` as read_identity() does; once that has
/// returned true, the result is a failure that says nothing about the file.
[[nodiscard]] std::expected<ReadResult, ReadFailure>
read_file(std::unique_ptr<decode::Source> audio, std::unique_ptr<decode::Source> tags,
          const std::function<bool()>& stopping);

} // namespace ks::worker_app
