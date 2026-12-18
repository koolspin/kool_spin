// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// The synthetic set (specs/bpm-evaluation/spec.md requirements 9 to 11): 48
// drum patterns and click tracks at known tempos and phases, made a block at
// a time, deterministically. Protected: it decides what the pull-request
// gate measures.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ks::bpm_evaluation {

enum class Pattern : std::uint8_t {
    Clicks,
    FourFloor,
    Breakbeat,
    TwoStep,
    HalfTime,
    Downtempo,
};

/// The instruments a pattern plays.
enum class Instrument : std::uint8_t {
    Kick,
    Click,
    Snare,
    Clap,
    ClosedHat,
    OpenHat,
    Bass,
    SubBass,
};

/// One hit of a pattern: where it falls in the bar, in beats from 0 to 4.
struct Hit {
    double position = 0.0;
    Instrument instrument = Instrument::Kick;
};

/// The hits of one bar of `pattern`.
[[nodiscard]] std::span<const Hit> pattern_hits(Pattern pattern);

/// The name a pattern's tracks begin with, such as "four-floor".
[[nodiscard]] std::string pattern_name(Pattern pattern);

/// One track of the set.
struct SyntheticTrack {
    /// `<pattern>-<n>`, n from 1 to 8.
    std::string name;
    Pattern pattern = Pattern::Clicks;
    /// The true tempo.
    double bpm = 0.0;
    std::uint32_t rate = 44'100;
    double seconds = 0.0;
    /// When the first beat falls, in seconds: within the first beat's period.
    double first_beat = 0.0;
    /// Whether the first 8 bars have no drums, only a pad.
    bool intro = false;
    /// Whether 8 bars in the middle have no drums, only a pad.
    bool breakdown = false;

    [[nodiscard]] std::uint64_t frames() const;
    /// A beat's length, in seconds.
    [[nodiscard]] double period() const;
    /// Whether the drums play in bar `bar`, counted from the first beat.
    [[nodiscard]] bool drums_in_bar(std::int64_t bar) const;
};

/// The 48 tracks, in name order.
[[nodiscard]] std::vector<SyntheticTrack> synthetic_set();

/// Every beat of the track's tempo, from the first beat to the end, in frames
/// (with their fractions): drum sections, intros, and breakdowns alike.
[[nodiscard]] std::vector<double> true_beats(const SyntheticTrack& track);

/// Which parts of a track are made: a bit for each.
namespace voice {
inline constexpr unsigned kKick = 1U << 0U;
inline constexpr unsigned kClick = 1U << 1U;
inline constexpr unsigned kSnare = 1U << 2U;
inline constexpr unsigned kClap = 1U << 3U;
inline constexpr unsigned kHats = 1U << 4U;
inline constexpr unsigned kBass = 1U << 5U;
inline constexpr unsigned kPad = 1U << 6U;
inline constexpr unsigned kFloor = 1U << 7U;
inline constexpr unsigned kAll = 0xffU;
} // namespace voice

/// Makes a track's samples, a block at a time: the same samples however the
/// track is split into reads.
class SyntheticSource {
public:
    explicit SyntheticSource(SyntheticTrack track, unsigned voices = voice::kAll);

    /// Writes the next frames into `out`, interleaved stereo, both channels
    /// the same, and returns how many: out.size() / 2, fewer only at the end
    /// of the track, then 0.
    std::size_t read(std::span<float> out);

    [[nodiscard]] const SyntheticTrack& track() const noexcept { return track_; }

private:
    /// The bar that `frame` is in, counted from the first beat; negative
    /// before it.
    [[nodiscard]] std::int64_t bar_of(std::uint64_t frame) const;
    /// Adds hit number `index` of bar `bar` to `values`, the block's frames
    /// from `begin`.
    void add_hit(std::int64_t bar, std::uint64_t index, const Hit& hit, std::uint64_t begin,
                 std::span<double> values) const;
    /// The pad at `frame`, in bar `bar`, which has no drums.
    [[nodiscard]] double pad(std::uint64_t frame, std::int64_t bar) const;

    SyntheticTrack track_;
    unsigned voices_;
    std::uint64_t seed_;
    std::uint64_t frame_ = 0;
    std::uint64_t frames_;
};

} // namespace ks::bpm_evaluation
