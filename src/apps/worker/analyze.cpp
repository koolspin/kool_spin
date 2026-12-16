// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/worker_app/analyze.h>

#include <ks/analysis/analyzer.h>
#include <ks/analysis/results.h>
#include <ks/analysis/versions.h>
#include <ks/decode/decoder.h>
#include <ks/decode/identity.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/messages.h>
#include <ks/ipc/track_segment.h>
#include <ks/worker_app/read.h>

#include "watched_source.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ks::worker_app {

namespace {

/// A failure that says nothing about the file: the job was stopped, or its
/// segment isn't one it can use.
ReadFailure unavailable(std::string text) {
    return ReadFailure{.code = ipc::ErrorCode::Unavailable, .text = std::move(text)};
}

ReadFailure refused(std::string text) {
    return ReadFailure{.code = ipc::ErrorCode::Refused, .text = std::move(text)};
}

/// The summary of `found`, the analysis of a track at `rate` whose audio
/// hash is `hash`.
ipc::msg::Analysis summary_of(const analysis::Analysis& found, std::uint32_t rate,
                              decode::AudioHash hash) {
    return ipc::msg::Analysis{.hash_low = hash.low,
                              .hash_high = hash.high,
                              .hash_version = decode::kAudioHashVersion,
                              .beats_version = analysis::kBeatsVersion,
                              .loudness_version = analysis::kLoudnessVersion,
                              .waveform_version = analysis::kWaveformVersion,
                              .sample_rate = rate,
                              .frames = found.frames,
                              .has_grid = found.grid.has_value(),
                              .bpm = found.grid ? found.grid->bpm : 0.0,
                              .first_beat = found.grid ? found.grid->first_beat : 0.0,
                              .beats = found.beats.size(),
                              .has_integrated = found.loudness.integrated.has_value(),
                              .integrated = found.loudness.integrated.value_or(0.0),
                              .range = found.loudness.range,
                              .has_true_peak = found.loudness.true_peak.has_value(),
                              .true_peak = found.loudness.true_peak.value_or(0.0),
                              .frames_per_point = found.waveform.frames_per_point,
                              .points = found.waveform.points.size()};
}

} // namespace

std::expected<AnalyzeResult, ReadFailure> analyze_file(std::unique_ptr<decode::Source> file,
                                                       std::span<std::byte> segment,
                                                       const std::function<bool()>& stopping) {
    if (segment.size() < ipc::kAnalysisSegmentSize) {
        return std::unexpected{unavailable("the analysis segment is too small")};
    }
    if (stopping()) {
        return std::unexpected{unavailable("stopped")};
    }
    std::optional<int> failed;
    std::expected<decode::Decoder, decode::Refusal> decoder =
        decode::Decoder::open_hashing(std::make_unique<WatchedSource>(std::move(file), failed));
    if (failed) {
        return std::unexpected{cant_read_now(*failed)};
    }
    if (!decoder) {
        return std::unexpected{refused(decoder.error().text)};
    }

    // Requirement 18: decode the whole stream once, into the analyzers.
    const std::uint32_t rate = decoder->info().sample_rate;
    analysis::Analyzer analyzer{rate};
    std::vector<float> chunk(decode::kDecodeChunkFrames * 2);
    std::uint64_t frames = 0;
    for (;;) {
        // Each chunk takes well under 10 ms (requirement 20).
        if (stopping()) {
            return std::unexpected{unavailable("stopped")};
        }
        const std::expected<std::size_t, decode::DecodeError> read = decoder->read(chunk);
        if (failed) {
            return std::unexpected{cant_read_now(*failed)};
        }
        if (!read) {
            return std::unexpected{refused(read.error().text)};
        }
        if (*read == 0) {
            break;
        }
        frames += *read;
        if (frames > ipc::kMaxTrackFrames) {
            return std::unexpected{refused("it's longer than a track can hold")};
        }
        analyzer.add(std::span{chunk}.first(*read * 2));
    }
    const std::optional<decode::AudioHash> hash = decoder->audio_hash();
    if (!hash) {
        return std::unexpected{refused("its audio couldn't be hashed")};
    }
    const analysis::Analysis found = analyzer.finish();

    // The beats and the waveform go into the segment; the rest into the
    // message. The analyzers can't give more than the segment holds for a
    // track of at most kMaxTrackFrames (requirement 12), but a summary that
    // the protocol would refuse is never sent.
    AnalyzeResult result{.analysis = summary_of(found, rate, *hash)};
    if (found.beats.size() > ipc::kMaxAnalysisBeats ||
        found.waveform.points.size() > ipc::kMaxWaveformPoints ||
        !ipc::encode(ipc::Message{.request_id = 1, .body = ipc::msg::Analyzed{result.analysis}})) {
        return std::unexpected{refused("its analysis is out of range")};
    }
    const std::span<const std::uint64_t> beats{found.beats};
    const std::span<const ipc::WaveformPoint> points{found.waveform.points};
    if (!beats.empty()) {
        std::memcpy(segment.subspan(ipc::kAnalysisBeatsOffset, beats.size_bytes()).data(),
                    beats.data(), beats.size_bytes());
    }
    if (!points.empty()) {
        std::memcpy(segment.subspan(ipc::kAnalysisWaveformOffset, points.size_bytes()).data(),
                    points.data(), points.size_bytes());
    }
    return result;
}

} // namespace ks::worker_app
