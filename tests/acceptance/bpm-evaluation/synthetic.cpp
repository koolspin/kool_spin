// SPDX-License-Identifier: GPL-3.0-or-later
#include "synthetic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

namespace ks::bpm_evaluation {

namespace {

using std::numbers::pi;

/// The bars at the start, or in the middle, without drums.
constexpr std::int64_t kQuietBars = 8;

constexpr Hit at(double position, Instrument instrument) {
    return Hit{.position = position, .instrument = instrument};
}

constexpr std::array kClicks{
    at(0.0, Instrument::Click),
    at(1.0, Instrument::Click),
    at(2.0, Instrument::Click),
    at(3.0, Instrument::Click),
};

constexpr std::array kFourFloor{
    at(0.0, Instrument::Kick),    at(1.0, Instrument::Kick),    at(2.0, Instrument::Kick),
    at(3.0, Instrument::Kick),    at(1.0, Instrument::Clap),    at(3.0, Instrument::Clap),
    at(0.5, Instrument::OpenHat), at(1.5, Instrument::OpenHat), at(2.5, Instrument::OpenHat),
    at(3.5, Instrument::OpenHat), at(0.5, Instrument::Bass),    at(1.5, Instrument::Bass),
    at(2.5, Instrument::Bass),    at(3.5, Instrument::Bass),
};

constexpr std::array kBreakbeat{
    at(0.0, Instrument::Kick),      at(1.5, Instrument::Kick),      at(1.0, Instrument::Snare),
    at(3.0, Instrument::Snare),     at(0.0, Instrument::ClosedHat), at(0.5, Instrument::ClosedHat),
    at(1.0, Instrument::ClosedHat), at(1.5, Instrument::ClosedHat), at(2.0, Instrument::ClosedHat),
    at(2.5, Instrument::ClosedHat), at(3.0, Instrument::ClosedHat), at(3.5, Instrument::ClosedHat),
};

constexpr std::array kTwoStep{
    at(0.0, Instrument::Kick),      at(2.5, Instrument::Kick),      at(1.0, Instrument::Snare),
    at(3.0, Instrument::Snare),     at(0.0, Instrument::ClosedHat), at(0.5, Instrument::ClosedHat),
    at(1.0, Instrument::ClosedHat), at(1.5, Instrument::ClosedHat), at(2.0, Instrument::ClosedHat),
    at(2.5, Instrument::ClosedHat), at(3.0, Instrument::ClosedHat), at(3.5, Instrument::ClosedHat),
    at(0.0, Instrument::SubBass),   at(2.5, Instrument::SubBass),
};

constexpr std::array kHalfTime{
    at(0.0, Instrument::Kick),
    at(2.0, Instrument::Snare),
    at(0.0, Instrument::ClosedHat),
    at(0.5, Instrument::ClosedHat),
    at(1.0, Instrument::ClosedHat),
    at(1.0 + (1.0 / 3.0), Instrument::ClosedHat),
    at(1.0 + (2.0 / 3.0), Instrument::ClosedHat),
    at(2.0, Instrument::ClosedHat),
    at(2.5, Instrument::ClosedHat),
    at(3.0, Instrument::ClosedHat),
    at(3.0 + (1.0 / 3.0), Instrument::ClosedHat),
    at(3.0 + (2.0 / 3.0), Instrument::ClosedHat),
    at(0.0, Instrument::SubBass),
};

constexpr std::array kDowntempo{
    at(0.0, Instrument::Kick),
    at(1.0 + (2.0 / 3.0), Instrument::Kick),
    at(2.0, Instrument::Kick),
    at(1.0, Instrument::Snare),
    at(3.0, Instrument::Snare),
    at(0.0, Instrument::ClosedHat),
    at(2.0 / 3.0, Instrument::ClosedHat),
    at(1.0, Instrument::ClosedHat),
    at(1.0 + (2.0 / 3.0), Instrument::ClosedHat),
    at(2.0, Instrument::ClosedHat),
    at(2.0 + (2.0 / 3.0), Instrument::ClosedHat),
    at(3.0, Instrument::ClosedHat),
    at(3.0 + (2.0 / 3.0), Instrument::ClosedHat),
};

struct PatternTempos {
    Pattern pattern;
    std::array<double, 8> tempos;
};

/// Each pattern's eight tempos, over its genre's range, none a whole number.
constexpr std::array kTempos{
    PatternTempos{.pattern = Pattern::Clicks,
                  .tempos = {60.37, 77.81, 92.14, 105.66, 121.29, 138.52, 157.03, 179.48}},
    PatternTempos{.pattern = Pattern::FourFloor,
                  .tempos = {118.42, 120.67, 122.93, 124.18, 126.55, 128.71, 131.36, 134.84}},
    PatternTempos{.pattern = Pattern::Breakbeat,
                  .tempos = {125.27, 127.43, 129.88, 131.61, 133.09, 135.74, 137.52, 139.66}},
    PatternTempos{.pattern = Pattern::TwoStep,
                  .tempos = {165.31, 167.18, 169.42, 170.86, 172.53, 174.07, 175.69, 177.84}},
    PatternTempos{.pattern = Pattern::HalfTime,
                  .tempos = {135.46, 137.29, 139.74, 140.93, 142.38, 144.61, 147.15, 149.72}},
    PatternTempos{.pattern = Pattern::Downtempo,
                  .tempos = {80.58, 83.21, 85.94, 88.47, 91.36, 93.82, 96.13, 99.27}},
};

/// SplitMix64's mixing function.
constexpr std::uint64_t mix_bits(std::uint64_t value) {
    value += 0x9e37'79b9'7f4a'7c15ULL;
    value = (value ^ (value >> 30U)) * 0xbf58'476d'1ce4'e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d0'49bb'1331'11ebULL;
    return value ^ (value >> 31U);
}

/// White noise from -1 to 1: a function of the seed and the frame, so that
/// it doesn't depend on how the track is read.
double white(std::uint64_t seed, std::uint64_t frame) {
    const std::uint64_t bits = mix_bits(seed ^ mix_bits(frame));
    return (static_cast<double>(bits >> 40U) / static_cast<double>(1ULL << 23U)) - 1.0;
}

/// Noise with its lows taken out: the difference of two white samples.
double bright(std::uint64_t seed, std::uint64_t frame) {
    return 0.5 * (white(seed, frame) - white(seed, frame - 1));
}

/// FNV-1a of `text`.
std::uint64_t hash(std::string_view text) {
    std::uint64_t value = 0xcbf2'9ce4'8422'2325ULL;
    for (const char c : text) {
        value = (value ^ static_cast<unsigned char>(c)) * 0x100'0000'01b3ULL;
    }
    return value;
}

/// How long a hit sounds, in seconds.
double length(Instrument instrument, double period) {
    switch (instrument) {
    case Instrument::Kick:
        return 0.3 * period;
    case Instrument::Click:
        return 0.03;
    case Instrument::Snare:
        return 0.2;
    case Instrument::Clap:
        return 0.15;
    case Instrument::ClosedHat:
        return 0.05;
    case Instrument::OpenHat:
        return 0.2;
    case Instrument::Bass:
        return 0.25 * period;
    case Instrument::SubBass:
        return 1.8 * period;
    }
    return 0.0;
}

unsigned voice_of(Instrument instrument) {
    switch (instrument) {
    case Instrument::Kick:
        return voice::kKick;
    case Instrument::Click:
        return voice::kClick;
    case Instrument::Snare:
        return voice::kSnare;
    case Instrument::Clap:
        return voice::kClap;
    case Instrument::ClosedHat:
    case Instrument::OpenHat:
        return voice::kHats;
    case Instrument::Bass:
    case Instrument::SubBass:
        return voice::kBass;
    }
    return 0;
}

/// A hit `t` seconds after it began, of `span` seconds; `seed` and `frame`
/// give its noise. Every hit fades to 0 at its end, and only a kick or a
/// click is above 0 at its first sample.
double sound(Instrument instrument, double t, double span, std::uint64_t seed,
             std::uint64_t frame) {
    const double tail = 1.0 - (t / span);
    const double fade = tail * tail;
    switch (instrument) {
    case Instrument::Kick: {
        // A sine falling from 150 to 50 Hz.
        const double phase = 2.0 * pi * ((50.0 * t) + (3.0 * (1.0 - std::exp(-t / 0.03))));
        return 0.6 * std::cos(phase) * std::exp(-t / 0.15) * fade;
    }
    case Instrument::Click:
        return 0.5 * std::cos(2.0 * pi * 1000.0 * t) * std::exp(-t / 0.008) * fade;
    case Instrument::Snare:
        return ((0.25 * white(seed, frame)) + (0.15 * std::sin(2.0 * pi * 180.0 * t))) *
               std::exp(-t / 0.05) * fade;
    case Instrument::Clap: {
        double envelope = 0.0;
        for (const double start : {0.0, 0.01, 0.02}) {
            if (t >= start) {
                envelope += std::exp(-(t - start) / 0.004);
            }
        }
        envelope += 0.3 * std::exp(-t / 0.04);
        return 0.25 * bright(seed, frame) * envelope * fade;
    }
    case Instrument::ClosedHat:
        return 0.1 * bright(seed, frame) * std::exp(-t / 0.012) * fade;
    case Instrument::OpenHat:
        return 0.08 * bright(seed, frame) * std::exp(-t / 0.06) * fade;
    case Instrument::Bass:
        return 0.15 * std::sin(2.0 * pi * 55.0 * t) * std::min(1.0, t / 0.005) * fade;
    case Instrument::SubBass:
        return 0.2 * std::sin(2.0 * pi * 41.2 * t) * std::min(1.0, t / 0.01) * tail;
    }
    return 0.0;
}

} // namespace

std::span<const Hit> pattern_hits(Pattern pattern) {
    switch (pattern) {
    case Pattern::Clicks:
        return kClicks;
    case Pattern::FourFloor:
        return kFourFloor;
    case Pattern::Breakbeat:
        return kBreakbeat;
    case Pattern::TwoStep:
        return kTwoStep;
    case Pattern::HalfTime:
        return kHalfTime;
    case Pattern::Downtempo:
        return kDowntempo;
    }
    return {};
}

std::string pattern_name(Pattern pattern) {
    switch (pattern) {
    case Pattern::Clicks:
        return "clicks";
    case Pattern::FourFloor:
        return "four-floor";
    case Pattern::Breakbeat:
        return "breakbeat";
    case Pattern::TwoStep:
        return "two-step";
    case Pattern::HalfTime:
        return "half-time";
    case Pattern::Downtempo:
        return "downtempo";
    }
    return {};
}

std::uint64_t SyntheticTrack::frames() const {
    return static_cast<std::uint64_t>(std::llround(seconds * rate));
}

double SyntheticTrack::period() const {
    return 60.0 / bpm;
}

bool SyntheticTrack::drums_in_bar(std::int64_t bar) const {
    if (intro && bar < kQuietBars) {
        return false;
    }
    if (breakdown) {
        const auto bars =
            static_cast<std::int64_t>(std::floor((seconds - first_beat) / (4.0 * period())));
        const std::int64_t start = (bars / 2) - (kQuietBars / 2);
        if (bar >= start && bar < start + kQuietBars) {
            return false;
        }
    }
    return true;
}

std::vector<SyntheticTrack> synthetic_set() {
    std::vector<SyntheticTrack> tracks;
    for (const PatternTempos& entry : kTempos) {
        int n = 0;
        for (const double bpm : entry.tempos) {
            SyntheticTrack track;
            track.name = pattern_name(entry.pattern) + "-" + std::to_string(n + 1);
            track.pattern = entry.pattern;
            track.bpm = bpm;
            track.rate = n % 2 == 0 ? 44'100 : 48'000;
            track.seconds = (n / 2) % 2 == 0 ? 30.0 : 120.0;
            // In whole hundredths of a beat: the fourth track's phase wraps to
            // exactly 0, which a sum of doubles may miss by a rounding that
            // differs between platforms, moving the track by a whole beat.
            const double phase = ((13 + (29 * n)) % 100) / 100.0;
            track.first_beat = phase * track.period();
            track.intro = n == 3 || n == 7;
            track.breakdown = n == 2 || n == 6;
            tracks.push_back(std::move(track));
            ++n;
        }
    }
    std::ranges::sort(tracks, {}, &SyntheticTrack::name);
    return tracks;
}

std::vector<double> true_beats(const SyntheticTrack& track) {
    std::vector<double> beats;
    const auto frames = static_cast<double>(track.frames());
    const double rate = track.rate;
    for (std::uint64_t n = 0;; ++n) {
        const double frame = (track.first_beat + (static_cast<double>(n) * track.period())) * rate;
        if (frame >= frames) {
            return beats;
        }
        beats.push_back(frame);
    }
}

SyntheticSource::SyntheticSource(SyntheticTrack track, unsigned voices)
    : track_{std::move(track)}, voices_{voices}, seed_{hash(track_.name)},
      frames_{track_.frames()} {}

std::int64_t SyntheticSource::bar_of(std::uint64_t frame) const {
    const double seconds = static_cast<double>(frame) / track_.rate;
    return static_cast<std::int64_t>(
        std::floor((seconds - track_.first_beat) / (4.0 * track_.period())));
}

void SyntheticSource::add_hit(std::int64_t bar, std::uint64_t index, const Hit& hit,
                              std::uint64_t begin, std::span<double> values) const {
    const double rate = track_.rate;
    const double period = track_.period();
    const double onset =
        track_.first_beat + (((static_cast<double>(bar) * 4.0) + hit.position) * period);
    const double span = length(hit.instrument, period);
    // The frames that might be in the hit, a frame wider each side; the test
    // below is the one that decides.
    const std::uint64_t end = begin + values.size();
    const double first = std::floor(onset * rate) - 1.0;
    const double last = std::ceil((onset + span) * rate) + 1.0;
    if (last < static_cast<double>(begin) || first >= static_cast<double>(end)) {
        return;
    }
    const std::uint64_t from =
        first <= static_cast<double>(begin) ? begin : static_cast<std::uint64_t>(first);
    const std::uint64_t to =
        last >= static_cast<double>(end) ? end : static_cast<std::uint64_t>(last);
    const std::uint64_t seed =
        mix_bits(seed_ ^ mix_bits((static_cast<std::uint64_t>(bar) << 8U) | index));
    for (std::uint64_t frame = from; frame < to; ++frame) {
        const double since = (static_cast<double>(frame) / rate) - onset;
        if (since >= 0.0 && since < span) {
            values[static_cast<std::size_t>(frame - begin)] +=
                sound(hit.instrument, since, span, seed, frame);
        }
    }
}

double SyntheticSource::pad(std::uint64_t frame, std::int64_t bar) const {
    std::int64_t first = bar;
    while (first > 0 && !track_.drums_in_bar(first - 1)) {
        --first;
    }
    std::int64_t last = bar;
    while (!track_.drums_in_bar(last + 1) && last - first < 64) {
        ++last;
    }
    const double bar_length = 4.0 * track_.period();
    const double t = static_cast<double>(frame) / track_.rate;
    const double start = track_.first_beat + (static_cast<double>(first) * bar_length);
    const double stop = track_.first_beat + (static_cast<double>(last + 1) * bar_length);
    const double envelope = std::min({1.0, (t - start) / 0.5, (stop - t) / 0.5});
    if (envelope <= 0.0) {
        return 0.0;
    }
    double chord = 0.0;
    for (const double frequency : {220.0, 261.63, 329.63}) {
        chord += std::sin(2.0 * pi * frequency * t);
    }
    return 0.05 * chord * envelope;
}

std::size_t SyntheticSource::read(std::span<float> out) {
    const std::uint64_t count = std::min<std::uint64_t>(out.size() / 2, frames_ - frame_);
    if (count == 0) {
        return 0;
    }
    const std::uint64_t begin = frame_;
    const std::uint64_t end = begin + count;
    std::vector<double> mix(static_cast<std::size_t>(count), 0.0);
    const std::span<double> values{mix};

    // The hits, a hit at a time over the block. A hit is shorter than a bar,
    // so a frame hears only its own bar's hits and the bar before's. Each
    // frame's sum is taken in the same order however the track is split into
    // reads: bar by bar, then hit by hit, then the pad and the noise floor.
    for (std::int64_t bar = std::max<std::int64_t>(0, bar_of(begin) - 1); bar <= bar_of(end - 1);
         ++bar) {
        if (!track_.drums_in_bar(bar)) {
            continue;
        }
        std::uint64_t index = 0;
        for (const Hit& hit : pattern_hits(track_.pattern)) {
            ++index;
            if ((voices_ & voice_of(hit.instrument)) != 0) {
                add_hit(bar, index, hit, begin, values);
            }
        }
    }
    // The pad, over each section without drums, fading in and out over half
    // a second at its edges; then the noise floor.
    for (std::uint64_t frame = begin; frame < end; ++frame) {
        double& value = values[static_cast<std::size_t>(frame - begin)];
        const std::int64_t bar = bar_of(frame);
        if ((voices_ & voice::kPad) != 0 && bar >= 0 && !track_.drums_in_bar(bar)) {
            value += pad(frame, bar);
        }
        if ((voices_ & voice::kFloor) != 0) {
            value += 0.001 * white(seed_ ^ 0xf100'0000ULL, frame);
        }
    }

    std::size_t written = 0;
    for (const double value : values) {
        const auto sample = static_cast<float>(value);
        out[written] = sample;
        out[written + 1] = sample;
        written += 2;
    }
    frame_ = end;
    return static_cast<std::size_t>(count);
}

} // namespace ks::bpm_evaluation
