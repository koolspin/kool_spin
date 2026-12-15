// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// @file
/// The analysis job's work, without its process (specs/analysis-job/spec.md
/// requirement 18): from a source for a file and the worker's mapping of the
/// analysis segment to the Analyzed or the Error that answers for it, so that
/// a test can give it sources that fail.

#include <ks/decode/decoder.h>
#include <ks/ipc/messages.h>
#include <ks/worker_app/read.h>

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <span>

namespace ks::worker_app {

/// A file that was analyzed: the summary for the Analyzed message. The beats
/// and the waveform are in the segment.
struct AnalyzeResult {
    ipc::msg::Analysis analysis;
};

/// Analyzes the file that `file` reads: opens it as Decoder::open() does,
/// refusing what that refuses (TooLong included), reads it as if it ended
/// before its ID3v1 and APEv2 tags, hashes each packet as read_identity()
/// does, decodes it once into an analysis::Analyzer, and writes the beats and
/// the waveform into `segment`, at ipc::kAnalysisBeatsOffset and
/// ipc::kAnalysisWaveformOffset.
///
/// `segment` is the worker's own read-write mapping of the whole analysis
/// segment, whose header Region::map() has checked. One smaller than
/// ipc::kAnalysisSegmentSize is Unavailable: the segment is the supervisor's,
/// not the file's, fault. A refusal, or decoding that fails partway, is
/// Refused. A read or size of `file` that fails with an error other than
/// EINVAL is Unavailable, as for read_file(). Calls `stopping()` at least
/// every 10 ms while it decodes; once that has returned true, the result is a
/// failure that says nothing about the file.
[[nodiscard]] std::expected<AnalyzeResult, ReadFailure>
analyze_file(std::unique_ptr<decode::Source> file, std::span<std::byte> segment,
             const std::function<bool()>& stopping);

} // namespace ks::worker_app
