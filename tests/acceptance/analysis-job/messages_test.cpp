// SPDX-License-Identifier: GPL-3.0-or-later
// Acceptance tests for specs/analysis-job/spec.md: the message types it adds
// (requirements 14 and 15), and what the client accepts from an analysis
// segment (requirement 16).

#include <ks/ipc/messages.h>

#include <ks/analysis/results.h>
#include <ks/client/analysis.h>
#include <ks/decode/identity.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/frame.h>
#include <ks/ipc/log.h>
#include <ks/ipc/region.h>
#include <ks/ipc/track_segment.h>
#include <ks/worker_app/analyze.h>

#include "analysis_support.h"
#include "decode_support.h"
#include "read_support.h"
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace test = ks::analysis_job::test;
namespace msg = ks::ipc::msg;
using ks::ipc::decode;
using ks::ipc::encode;
using ks::ipc::Frame;
using ks::ipc::kMaxAnalysisBeats;
using ks::ipc::kMaxTrackFrames;
using ks::ipc::kMaxTrackRate;
using ks::ipc::kMinTrackRate;
using ks::ipc::Message;
using ks::ipc::MessageError;
using ks::ipc::MessageType;
using ks::ipc::WaveformPoint;

constexpr double kInfinity = std::numeric_limits<double>::infinity();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

/// Appends `value` to `body`, little-endian, in `size` bytes.
void append(std::vector<std::byte>& body, std::uint64_t value, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        body.push_back(static_cast<std::byte>(value & 0xFFU));
        value >>= 8U;
    }
}

/// Appends `value` as an f64: its IEEE 754 bits, as a u64.
void append_f64(std::vector<std::byte>& body, double value) {
    append(body, std::bit_cast<std::uint64_t>(value), 8);
}

/// The fields of an analysis, as a test writes them out by hand: integers
/// wide enough to hold a value no field may have, and flags as integers.
struct Fields {
    std::uint64_t hash_low = 0x0123'4567'89AB'CDEFULL;
    std::uint64_t hash_high = 0xFEDC'BA98'7654'3210ULL;
    std::uint64_t hash_version = 2;
    std::uint64_t beats_version = 1;
    std::uint64_t loudness_version = 1;
    std::uint64_t waveform_version = 1;
    std::uint64_t sample_rate = 44'100;
    std::uint64_t frames = 13'230'000;
    std::uint64_t has_grid = 1;
    double bpm = 124.0;
    double first_beat = 1'234.5;
    std::uint64_t beats = 620;
    std::uint64_t has_integrated = 1;
    double integrated = -8.4;
    double range = 5.2;
    std::uint64_t has_true_peak = 1;
    double true_peak = 0.3;
    std::uint64_t frames_per_point = 441;
    std::uint64_t points = 30'000;
};

/// An analysis's body, written out by hand (requirement 15).
std::vector<std::byte> analysis_body(const Fields& fields) {
    std::vector<std::byte> body;
    append(body, fields.hash_low, 8);
    append(body, fields.hash_high, 8);
    append(body, fields.hash_version, 4);
    append(body, fields.beats_version, 4);
    append(body, fields.loudness_version, 4);
    append(body, fields.waveform_version, 4);
    append(body, fields.sample_rate, 4);
    append(body, fields.frames, 8);
    append(body, fields.has_grid, 1);
    append_f64(body, fields.bpm);
    append_f64(body, fields.first_beat);
    append(body, fields.beats, 8);
    append(body, fields.has_integrated, 1);
    append_f64(body, fields.integrated);
    append_f64(body, fields.range);
    append(body, fields.has_true_peak, 1);
    append_f64(body, fields.true_peak);
    append(body, fields.frames_per_point, 4);
    append(body, fields.points, 8);
    return body;
}

Frame frame(MessageType type, std::uint32_t request_id, std::vector<std::byte> body,
            std::uint8_t descriptors = 0) {
    return Frame{.type = static_cast<std::uint16_t>(type),
                 .request_id = request_id,
                 .descriptor_count = descriptors,
                 .body = std::move(body)};
}

/// The error decoding `fields` as an Analyzed, and as a FileAnalyzed, gives,
/// if both give the same one; nothing if both decode.
std::optional<MessageError> analysis_error(const Fields& fields) {
    const std::expected<Message, MessageError> analyzed =
        decode(frame(MessageType::Analyzed, 7, analysis_body(fields), 0));
    const std::expected<Message, MessageError> file_analyzed =
        decode(frame(MessageType::FileAnalyzed, 7, analysis_body(fields), 1));
    if (analyzed && file_analyzed) {
        return std::nullopt;
    }
    if (analyzed.has_value() != file_analyzed.has_value()) {
        // Different answers: report something neither gives.
        return MessageError::UnknownType;
    }
    return analyzed.error() == file_analyzed.error() ? std::optional{analyzed.error()}
                                                     : std::optional{MessageError::UnknownType};
}

/// The fields of `analysis`.
Fields fields_of(const msg::Analysis& analysis) {
    return Fields{.hash_low = analysis.hash_low,
                  .hash_high = analysis.hash_high,
                  .hash_version = analysis.hash_version,
                  .beats_version = analysis.beats_version,
                  .loudness_version = analysis.loudness_version,
                  .waveform_version = analysis.waveform_version,
                  .sample_rate = analysis.sample_rate,
                  .frames = analysis.frames,
                  .has_grid = analysis.has_grid ? 1U : 0U,
                  .bpm = analysis.bpm,
                  .first_beat = analysis.first_beat,
                  .beats = analysis.beats,
                  .has_integrated = analysis.has_integrated ? 1U : 0U,
                  .integrated = analysis.integrated,
                  .range = analysis.range,
                  .has_true_peak = analysis.has_true_peak ? 1U : 0U,
                  .true_peak = analysis.true_peak,
                  .frames_per_point = analysis.frames_per_point,
                  .points = analysis.points};
}

/// An analysis with every field at a limit: the longest track at the lowest
/// rate, the slowest grid at its last frame, the most beats, and the lowest
/// loudness.
msg::Analysis lowest_limits() {
    constexpr std::uint32_t kPerPoint = kMinTrackRate / 100;
    return msg::Analysis{.hash_low = std::numeric_limits<std::uint64_t>::max(),
                         .hash_high = 0,
                         .hash_version = std::numeric_limits<std::uint32_t>::max(),
                         .beats_version = 1,
                         .loudness_version = 1,
                         .waveform_version = 1,
                         .sample_rate = kMinTrackRate,
                         .frames = kMaxTrackFrames,
                         .has_grid = true,
                         .bpm = ks::ipc::kMinAnalysisBpm,
                         .first_beat = static_cast<double>(kMaxTrackFrames),
                         .beats = kMaxAnalysisBeats,
                         .has_integrated = true,
                         .integrated = ks::ipc::kMinIntegratedLoudness,
                         .range = 0.0,
                         .has_true_peak = true,
                         .true_peak = ks::ipc::kMinTruePeak,
                         .frames_per_point = kPerPoint,
                         .points = ks::ipc::waveform_points(kMaxTrackFrames, kPerPoint)};
}

/// An analysis at the other limits: the highest rate, the fastest grid at
/// frame 0, and the loudest; and one at none: no grid, beats, or loudness,
/// and no frames.
msg::Analysis highest_limits() {
    constexpr std::uint32_t kPerPoint = kMaxTrackRate / 100;
    return msg::Analysis{.hash_low = 1,
                         .hash_high = 2,
                         .hash_version = 1,
                         .beats_version = std::numeric_limits<std::uint32_t>::max(),
                         .loudness_version = std::numeric_limits<std::uint32_t>::max(),
                         .waveform_version = std::numeric_limits<std::uint32_t>::max(),
                         .sample_rate = kMaxTrackRate,
                         .frames = 1'000,
                         .has_grid = true,
                         .bpm = ks::ipc::kMaxAnalysisBpm,
                         .first_beat = 0.0,
                         .beats = 1'000,
                         .has_integrated = true,
                         .integrated = ks::ipc::kMaxIntegratedLoudness,
                         .range = ks::ipc::kMaxLoudnessRange,
                         .has_true_peak = true,
                         .true_peak = ks::ipc::kMaxTruePeak,
                         .frames_per_point = kPerPoint,
                         .points = 1};
}

msg::Analysis empty_analysis() {
    return msg::Analysis{.hash_low = 1,
                         .hash_high = 2,
                         .hash_version = 1,
                         .beats_version = 1,
                         .loudness_version = 1,
                         .waveform_version = 1,
                         .sample_rate = 44'100,
                         .frames = 0,
                         .has_grid = false,
                         .bpm = 0.0,
                         .first_beat = 0.0,
                         .beats = 0,
                         .has_integrated = false,
                         .integrated = 0.0,
                         .range = 0.0,
                         .has_true_peak = false,
                         .true_peak = 0.0,
                         .frames_per_point = 441,
                         .points = 0};
}

/// Each of the four types with `analysis`, its descriptor count, and request
/// ID `id`.
std::vector<std::pair<Message, std::uint8_t>> all_four(const msg::Analysis& analysis,
                                                       std::uint32_t id) {
    return {{Message{.request_id = id, .body = msg::AnalyzeFile{}}, 1},
            {Message{.request_id = id, .body = msg::Analyze{}}, 2},
            {Message{.request_id = id, .body = msg::Analyzed{.analysis = analysis}}, 0},
            {Message{.request_id = id, .body = msg::FileAnalyzed{.analysis = analysis}}, 1}};
}

/// A summary of `found`, as a worker would send it, with a made-up hash.
msg::Analysis summary_for(const ks::analysis::Analysis& found, std::uint32_t rate) {
    ks::decode::AudioIdentity identity;
    identity.hash = {.low = 3, .high = 4};
    return test::summary_of(found, rate, identity);
}

/// A segment holding `beats` and `points`, and a summary saying so, for a
/// track of `frames` frames at 44.1 kHz with a grid and loudness.
struct Written {
    std::unique_ptr<ks::decode::test::Segment> segment;
    msg::Analysis summary;
};

Written written(std::span<const std::uint64_t> beats, std::uint64_t frames) {
    Written result{.segment = test::make_analysis_segment(), .summary = empty_analysis()};
    std::vector<WaveformPoint> points(ks::ipc::waveform_points(frames, 441));
    std::uint8_t value = 0;
    for (WaveformPoint& point : points) {
        point = WaveformPoint{.low = value,
                              .mid = static_cast<std::uint8_t>(value + 1),
                              .high = static_cast<std::uint8_t>(value + 2)};
        value = static_cast<std::uint8_t>(value + 3);
    }
    test::write_segment(*result.segment->region, beats, points);
    result.summary.frames = frames;
    result.summary.beats = beats.size();
    result.summary.points = points.size();
    result.summary.has_grid = true;
    result.summary.bpm = 120.0;
    result.summary.first_beat = 0.5;
    result.summary.has_integrated = true;
    result.summary.integrated = -9.0;
    result.summary.range = 4.0;
    result.summary.has_true_peak = true;
    result.summary.true_peak = -0.5;
    return result;
}

} // namespace

TEST_CASE("Messages: analyzing a file", "[analysis-job][messages]") {
    SECTION("the numbers") {
        CHECK(static_cast<int>(MessageType::AnalyzeFile) == 32);
        CHECK(static_cast<int>(MessageType::Analyze) == 33);
        CHECK(static_cast<int>(MessageType::Analyzed) == 34);
        CHECK(static_cast<int>(MessageType::FileAnalyzed) == 35);
        CHECK(ks::ipc::kMinAnalysisBpm == 10.0);
        CHECK(ks::ipc::kMaxAnalysisBpm == 1'000.0);
        CHECK(ks::ipc::kMinIntegratedLoudness == -200.0);
        CHECK(ks::ipc::kMaxIntegratedLoudness == 20.0);
        CHECK(ks::ipc::kMaxLoudnessRange == 200.0);
        CHECK(ks::ipc::kMinTruePeak == -200.0);
        CHECK(ks::ipc::kMaxTruePeak == 40.0);
        // The next type is unknown: 36 to 41 are the UI's.
        CHECK(decode(Frame{.type = 42, .request_id = 1, .descriptor_count = 0, .body = {}}) ==
              std::unexpected{MessageError::UnknownType});
    }

    SECTION("round trips, at the limits") {
        for (const msg::Analysis& analysis :
             {lowest_limits(), highest_limits(), empty_analysis()}) {
            for (const auto& [message, descriptors] : all_four(analysis, 9)) {
                CAPTURE(message.body.index());
                const std::expected<Frame, MessageError> encoded = encode(message);
                REQUIRE(encoded.has_value());
                CHECK(encoded->descriptor_count == descriptors);
                CHECK(encoded->request_id == 9);
                CHECK(decode(*encoded) == message);
            }
        }
        // The body is exactly the hand-written one.
        const std::expected<Frame, MessageError> encoded =
            encode(Message{.request_id = 3, .body = msg::Analyzed{.analysis = lowest_limits()}});
        REQUIRE(encoded.has_value());
        CHECK(encoded->body == analysis_body(fields_of(lowest_limits())));
        CHECK(analysis_error(fields_of(lowest_limits())) == std::nullopt);
        CHECK(analysis_error(fields_of(highest_limits())) == std::nullopt);
        CHECK(analysis_error(fields_of(empty_analysis())) == std::nullopt);
    }

    SECTION("descriptors and request IDs") {
        for (const auto& [message, descriptors] : all_four(empty_analysis(), 9)) {
            const std::expected<Frame, MessageError> encoded = encode(message);
            REQUIRE(encoded.has_value());
            CAPTURE(encoded->type);
            for (std::uint8_t wrong = 0; wrong <= 3; ++wrong) {
                if (wrong == descriptors) {
                    continue;
                }
                Frame other = *encoded;
                other.descriptor_count = wrong;
                CHECK(decode(other) == std::unexpected{MessageError::WrongFdCount});
            }
            Frame zero = *encoded;
            zero.request_id = 0;
            CHECK(decode(zero) == std::unexpected{MessageError::WrongRequestId});
            Message unnumbered = message;
            unnumbered.request_id = 0;
            CHECK(encode(unnumbered) == std::unexpected{MessageError::WrongRequestId});
        }
        // The empty requests have empty bodies.
        CHECK(decode(frame(MessageType::AnalyzeFile, 1, {std::byte{0}}, 1)) ==
              std::unexpected{MessageError::LongBody});
        CHECK(decode(frame(MessageType::Analyze, 1, {std::byte{0}}, 2)) ==
              std::unexpected{MessageError::LongBody});
    }

    SECTION("lengths") {
        std::vector<std::byte> body = analysis_body(Fields{});
        body.pop_back();
        CHECK(decode(frame(MessageType::Analyzed, 1, body)) ==
              std::unexpected{MessageError::ShortBody});
        body.push_back(std::byte{0});
        body.push_back(std::byte{0});
        CHECK(decode(frame(MessageType::Analyzed, 1, body)) ==
              std::unexpected{MessageError::LongBody});
    }

    SECTION("what decode() refuses") {
        const Fields good{};
        REQUIRE(analysis_error(good) == std::nullopt);
        std::vector<std::pair<std::string, Fields>> bad;
        const auto add = [&](std::string name, auto change) {
            Fields fields = good;
            change(fields);
            bad.emplace_back(std::move(name), fields);
        };
        add("hash_version 0", [](Fields& f) { f.hash_version = 0; });
        add("beats_version 0", [](Fields& f) { f.beats_version = 0; });
        add("loudness_version 0", [](Fields& f) { f.loudness_version = 0; });
        add("waveform_version 0", [](Fields& f) { f.waveform_version = 0; });
        add("rate too low", [](Fields& f) {
            f.sample_rate = kMinTrackRate - 1;
            f.frames_per_point = f.sample_rate / 100;
            f.points =
                ks::ipc::waveform_points(f.frames, static_cast<std::uint32_t>(f.frames_per_point));
        });
        add("rate too high", [](Fields& f) {
            f.sample_rate = kMaxTrackRate + 1;
            f.frames_per_point = f.sample_rate / 100;
            f.points =
                ks::ipc::waveform_points(f.frames, static_cast<std::uint32_t>(f.frames_per_point));
        });
        add("too many frames", [](Fields& f) {
            f.frames = kMaxTrackFrames + 1;
            f.points = ks::ipc::waveform_points(f.frames, 441);
        });
        add("has_grid 2", [](Fields& f) { f.has_grid = 2; });
        add("has_integrated 2", [](Fields& f) { f.has_integrated = 2; });
        add("has_true_peak 2", [](Fields& f) { f.has_true_peak = 2; });
        for (const double value : {kNaN, kInfinity, -kInfinity}) {
            add("bpm not finite", [&](Fields& f) { f.bpm = value; });
            add("first_beat not finite", [&](Fields& f) { f.first_beat = value; });
            add("integrated not finite", [&](Fields& f) { f.integrated = value; });
            add("range not finite", [&](Fields& f) { f.range = value; });
            add("true_peak not finite", [&](Fields& f) { f.true_peak = value; });
            add("an absent bpm not finite", [&](Fields& f) {
                f.has_grid = 0;
                f.bpm = value;
                f.first_beat = 0.0;
            });
        }
        add("bpm too low", [](Fields& f) { f.bpm = 9.99; });
        add("bpm too high", [](Fields& f) { f.bpm = 1'000.01; });
        add("first beat before 0", [](Fields& f) { f.first_beat = -0.5; });
        add("first beat after the end",
            [](Fields& f) { f.first_beat = static_cast<double>(f.frames) + 1.0; });
        add("more beats than frames", [](Fields& f) { f.beats = f.frames + 1; });
        add("more beats than the segment holds", [](Fields& f) {
            f.frames = kMaxTrackFrames;
            f.points = ks::ipc::waveform_points(f.frames, 441);
            f.beats = kMaxAnalysisBeats + 1;
        });
        add("integrated too low", [](Fields& f) { f.integrated = -200.1; });
        add("integrated too high", [](Fields& f) { f.integrated = 20.1; });
        add("range below 0", [](Fields& f) { f.range = -0.1; });
        add("range too high", [](Fields& f) { f.range = 200.1; });
        add("true peak too low", [](Fields& f) { f.true_peak = -200.1; });
        add("true peak too high", [](Fields& f) { f.true_peak = 40.1; });
        add("frames per point not rate / 100", [](Fields& f) { f.frames_per_point = 440; });
        add("frames per point 0", [](Fields& f) { f.frames_per_point = 0; });
        add("points too few", [](Fields& f) { f.points = 29'999; });
        add("points too many", [](Fields& f) { f.points = 30'001; });
        add("an absent grid not 0", [](Fields& f) {
            f.has_grid = 0;
            f.first_beat = 0.0;
        });
        add("an absent first beat not 0", [](Fields& f) {
            f.has_grid = 0;
            f.bpm = 0.0;
        });
        add("an absent integrated loudness not 0", [](Fields& f) { f.has_integrated = 0; });
        add("an absent true peak not 0", [](Fields& f) { f.has_true_peak = 0; });
        for (const auto& [name, fields] : bad) {
            CAPTURE(name);
            CHECK(analysis_error(fields) == MessageError::BadField);
        }

        // And encode() refuses what decode() does.
        msg::Analysis nan = empty_analysis();
        nan.range = kNaN;
        CHECK(encode(Message{.request_id = 1, .body = msg::Analyzed{.analysis = nan}}) ==
              std::unexpected{MessageError::BadField});
    }
}

TEST_CASE("Analysis segment: what the client accepts", "[analysis-job][messages]") {
    const std::vector<std::uint64_t> beats{100, 22'150, 44'200, 66'250};

    SECTION("a good segment") {
        const Written good = written(beats, 441'000);
        const std::expected<ks::analysis::Analysis, std::string> read =
            ks::client::read_analysis(good.segment->fd.get(), good.summary);
        CAPTURE(read.error_or(""));
        REQUIRE(read.has_value());
        CHECK(read->beats == beats);
        CHECK(read->frames == 441'000);
        CHECK(read->grid == ks::analysis::Grid{.bpm = 120.0, .first_beat = 0.5});
        CHECK(read->loudness.integrated == -9.0);
        CHECK(read->loudness.range == 4.0);
        CHECK(read->loudness.true_peak == -0.5);
        CHECK(read->waveform.frames_per_point == 441);
        REQUIRE(read->waveform.points.size() == 1'000);
        CHECK(read->waveform.points.at(1) == WaveformPoint{.low = 3, .mid = 4, .high = 5});
        CHECK(read->waveform.points == test::points_in(*good.segment->region, good.summary.points));
    }

    SECTION("no grid, no beats, no loudness") {
        Written none = written({}, 441'000);
        none.summary.has_grid = false;
        none.summary.bpm = 0.0;
        none.summary.first_beat = 0.0;
        none.summary.has_integrated = false;
        none.summary.integrated = 0.0;
        none.summary.has_true_peak = false;
        none.summary.true_peak = 0.0;
        const std::expected<ks::analysis::Analysis, std::string> read =
            ks::client::read_analysis(none.segment->fd.get(), none.summary);
        REQUIRE(read.has_value());
        CHECK(read->beats.empty());
        CHECK_FALSE(read->grid.has_value());
        CHECK_FALSE(read->loudness.integrated.has_value());
        CHECK_FALSE(read->loudness.true_peak.has_value());
    }

    SECTION("what it refuses") {
        const Written good = written(beats, 441'000);
        const msg::Analysis& summary = good.summary;

        // Another kind of segment.
        const std::unique_ptr<ks::decode::test::Segment> log = ks::decode::test::make_segment(
            ks::ipc::SegmentKind::Log, ks::ipc::kLogLayoutVersion, ks::ipc::kAnalysisSegmentSize);
        CHECK_FALSE(ks::client::read_analysis(log->fd.get(), summary).has_value());

        // Too small.
        const std::unique_ptr<ks::decode::test::Segment> small = ks::decode::test::make_segment(
            ks::ipc::SegmentKind::Analysis, ks::ipc::kAnalysisLayoutVersion, 1U << 20U);
        CHECK_FALSE(ks::client::read_analysis(small->fd.get(), summary).has_value());

        // Not a descriptor at all.
        CHECK_FALSE(ks::client::read_analysis(-1, summary).has_value());

        // Beats out of order, repeated, and at or after the end.
        for (const std::vector<std::uint64_t>& wrong :
             {std::vector<std::uint64_t>{100, 22'150, 22'000, 66'250},
              std::vector<std::uint64_t>{100, 22'150, 22'150, 66'250},
              std::vector<std::uint64_t>{100, 22'150, 44'200, 441'000},
              std::vector<std::uint64_t>{100, 22'150, 44'200, 1'000'000}}) {
            CAPTURE(wrong);
            const Written bad = written(wrong, 441'000);
            const std::expected<ks::analysis::Analysis, std::string> read =
                ks::client::read_analysis(bad.segment->fd.get(), bad.summary);
            CHECK_FALSE(read.has_value());
            CHECK_FALSE(read.error_or("").empty());
        }
    }

    SECTION("what a real job wrote") {
        const ks::ipc::test::TempDir dir;
        const std::filesystem::path path = dir.path() / "clicks.wav";
        const test::Signal clicks = test::click_track(120.0, 0.25, 20.0, 44'100);
        test::write_wav(path, clicks);

        const std::unique_ptr<ks::decode::test::Segment> segment = test::make_analysis_segment();
        const std::expected<ks::worker_app::AnalyzeResult, ks::worker_app::ReadFailure> job =
            ks::worker_app::analyze_file(ks::decode::test::source_for(path),
                                         segment->region->bytes(), ks::read_job::test::never);
        CAPTURE(job ? std::string{} : job.error().text);
        REQUIRE(job.has_value());
        const std::expected<ks::analysis::Analysis, std::string> read =
            ks::client::read_analysis(segment->fd.get(), job->analysis);
        REQUIRE(read.has_value());
        const ks::analysis::Analysis expected = test::analyze(test::decoded(path));
        CHECK(*read == expected);
        CHECK(summary_for(expected, 44'100).beats == job->analysis.beats);
    }
}
