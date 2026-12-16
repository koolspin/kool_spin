// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/analysis/analyzer.h>

#include <ks/analysis/grid.h>
#include <ks/analysis/results.h>
#include <ks/ipc/analysis_segment.h>
#include <ks/ipc/messages.h>

#include <dsp/onsets/DetectionFunction.h>
#include <dsp/tempotracking/TempoTrackV2.h>
#include <ebur128.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ks::analysis {

namespace {

// Requirement 5: the beat tracker, as Mixxx's analyzer uses qm-dsp.

/// The detection function's step, in frames: 512 at 44.1 kHz.
std::size_t step_of(std::uint32_t rate) noexcept {
    return static_cast<std::size_t>(std::lround(rate * 0.01161));
}

/// The detection function's window, in frames: the smallest power of two of
/// at least rate / 50, 1,024 at 44.1 kHz.
std::size_t window_of(std::uint32_t rate) noexcept {
    std::size_t window = 1;
    while (static_cast<double>(window) < rate / 50.0) {
        window *= 2;
    }
    return window;
}

/// The fewest detection-function values the tracker can use: it estimates
/// the tempo over frames of 512 values, 128 apart, and needs two of them.
constexpr std::size_t kMinTrackedSteps = 512 + 128 + 1;

/// Beats are kept from this many steps before the first value of the
/// detection function that shows music, to this many after the last.
constexpr std::size_t kMusicMargin = 4;

/// A detection-function value shows music if it is at least this fraction of
/// the largest.
constexpr double kMusicThreshold = 0.01;

/// A grid needs at least this many beats.
constexpr std::size_t kMinGridBeats = 4;

/// The most an interval between beats may differ from a whole number of
/// estimated periods, in periods, within a run of beats the grid is fitted
/// to.
constexpr double kMaxPeriodError = 0.25;

// Requirement 10: the waveform's crossovers.

constexpr double kLowCrossover = 250.0;
constexpr double kHighCrossover = 4'000.0;

/// The highest a crossover may be, as a fraction of the rate: one at or above
/// Nyquist can't be built, so at 8 kHz the 4 kHz crossover is at 3.6 kHz.
constexpr double kMaxCrossover = 0.45;

/// Filter state below this is flushed to 0, so that silence never leaves the
/// filters working on subnormal numbers.
constexpr double kFlushBelow = 1e-30;

/// How many frames of samples go to libebur128 at once, so that what it
/// finds doesn't depend on how add() was called.
constexpr std::size_t kLoudnessChunk = 4'096;

/// A second-order Butterworth section, transposed direct form II.
class Biquad {
public:
    enum class Kind : std::uint8_t { LowPass, HighPass };

    Biquad(Kind kind, double frequency, std::uint32_t rate) noexcept {
        const double cutoff = std::min(frequency, kMaxCrossover * rate);
        const double w0 = 2.0 * std::numbers::pi * cutoff / rate;
        const double cosine = std::cos(w0);
        // Q = 1 / sqrt(2): Butterworth.
        const double alpha = std::sin(w0) / std::numbers::sqrt2;
        const double a0 = 1.0 + alpha;
        if (kind == Kind::LowPass) {
            b0_ = (1.0 - cosine) / 2.0 / a0;
            b1_ = (1.0 - cosine) / a0;
        } else {
            b0_ = (1.0 + cosine) / 2.0 / a0;
            b1_ = -(1.0 + cosine) / a0;
        }
        b2_ = b0_;
        a1_ = -2.0 * cosine / a0;
        a2_ = (1.0 - alpha) / a0;
    }

    double process(double x) noexcept {
        const double y = (b0_ * x) + z1_;
        z1_ = (b1_ * x) - (a1_ * y) + z2_;
        z2_ = (b2_ * x) - (a2_ * y);
        if (std::abs(z1_) < kFlushBelow) {
            z1_ = 0.0;
        }
        if (std::abs(z2_) < kFlushBelow) {
            z2_ = 0.0;
        }
        return y;
    }

private:
    double b0_ = 0.0;
    double b1_ = 0.0;
    double b2_ = 0.0;
    double a1_ = 0.0;
    double a2_ = 0.0;
    double z1_ = 0.0;
    double z2_ = 0.0;
};

/// A fourth-order Linkwitz-Riley filter: two Butterworth sections.
class LinkwitzRiley {
public:
    LinkwitzRiley(Biquad::Kind kind, double frequency, std::uint32_t rate) noexcept
        : first_{kind, frequency, rate}, second_{kind, frequency, rate} {}

    double process(double x) noexcept { return second_.process(first_.process(x)); }

private:
    Biquad first_;
    Biquad second_;
};

/// A peak as a waveform byte: times 255, rounded, at most 255.
std::uint8_t byte_of(double peak) noexcept {
    return static_cast<std::uint8_t>(std::min(255.0, std::round(peak * 255.0)));
}

/// libebur128's state, destroyed with it.
struct Ebur128Destroy {
    void operator()(ebur128_state* state) const noexcept { ebur128_destroy(&state); }
};

/// True if `value` is from `low` to `high`; false for NaN.
bool in_range(double value, double low, double high) noexcept {
    return value >= low && value <= high;
}

/// The median of `values`, which isn't empty.
double median(std::vector<double> values) {
    const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
    std::ranges::nth_element(values, middle);
    return *middle;
}

/// The constant grid fitted to `beats` (requirement 6), or none.
std::optional<Grid> fit_grid(std::span<const std::uint64_t> beats, std::uint32_t rate,
                             std::uint64_t frames) {
    if (beats.size() < kMinGridBeats) {
        return std::nullopt;
    }
    std::vector<double> intervals;
    intervals.reserve(beats.size() - 1);
    for (std::size_t i = 1; i < beats.size(); ++i) {
        intervals.push_back(static_cast<double>(beats[i] - beats[i - 1]));
    }
    const double estimate = median(std::move(intervals));
    if (!(estimate > 0.0)) {
        return std::nullopt;
    }

    // Number each beat by the estimated periods since the one before it, so
    // that the estimate's error doesn't add up along the track. An interval
    // that isn't close to a whole number of periods, at least one, breaks
    // the beats into runs: the tracker sometimes moves from the beat to the
    // off-beat. The grid is fitted to the longest run.
    std::vector<std::pair<double, double>> points;
    std::vector<std::pair<double, double>> run;
    double number = 0.0;
    run.emplace_back(number, static_cast<double>(beats.front()));
    for (std::size_t i = 1; i < beats.size(); ++i) {
        const double periods = static_cast<double>(beats[i] - beats[i - 1]) / estimate;
        const double whole = std::round(periods);
        if (whole < 1.0 || std::abs(periods - whole) > kMaxPeriodError) {
            if (run.size() > points.size()) {
                points = run;
            }
            run.clear();
            number = 0.0;
        } else {
            number += whole;
        }
        run.emplace_back(number, static_cast<double>(beats[i]));
    }
    if (run.size() > points.size()) {
        points = std::move(run);
    }
    if (points.size() < kMinGridBeats) {
        return std::nullopt;
    }

    // Least squares: frame = first + number * period.
    const auto n = static_cast<double>(points.size());
    double sum_x = 0.0;
    double sum_y = 0.0;
    for (const auto& [x, y] : points) {
        sum_x += x;
        sum_y += y;
    }
    const double mean_x = sum_x / n;
    const double mean_y = sum_y / n;
    double sxx = 0.0;
    double sxy = 0.0;
    for (const auto& [x, y] : points) {
        sxx += (x - mean_x) * (x - mean_x);
        sxy += (x - mean_x) * (y - mean_y);
    }
    if (!(sxx > 0.0)) {
        return std::nullopt;
    }
    const double period = sxy / sxx;
    const double intercept = mean_y - (period * mean_x);
    if (!(period > 0.0) || !std::isfinite(intercept)) {
        return std::nullopt;
    }
    const double bpm = 60.0 * rate / period;
    if (!in_range(bpm, ipc::kMinAnalysisBpm, ipc::kMaxAnalysisBpm)) {
        return std::nullopt;
    }
    // The earliest beat of the grid at or after frame 0.
    double first = std::fmod(intercept, period);
    if (first < 0.0) {
        first += period;
    }
    if (!in_range(first, 0.0, static_cast<double>(frames))) {
        return std::nullopt;
    }
    return Grid{.bpm = bpm, .first_beat = first};
}

/// A loudness in dB, or none if it's not finite or below `lowest`; above
/// `highest`, `highest`.
std::optional<double> bounded(double value, double lowest, double highest) noexcept {
    if (!std::isfinite(value) || value < lowest) {
        return std::nullopt;
    }
    return std::min(value, highest);
}

} // namespace

struct Analyzer::State {
    explicit State(std::uint32_t sample_rate)
        : rate{sample_rate}, step{step_of(sample_rate)}, window{window_of(sample_rate)},
          frames_per_point{ipc::waveform_frames_per_point(sample_rate)},
          detector{std::make_unique<DetectionFunction>(DFConfig{
              .stepSize = static_cast<int>(step),
              .frameLength = static_cast<int>(window),
              .DFType = DF_COMPLEXSD,
              .dbRise = 3.0,
              .adaptiveWhitening = false,
              .whiteningRelaxCoeff = -1.0,
              .whiteningFloor = -1.0,
          })},
          low{Biquad::Kind::LowPass, kLowCrossover, sample_rate},
          rest{Biquad::Kind::HighPass, kLowCrossover, sample_rate},
          mid{Biquad::Kind::LowPass, kHighCrossover, sample_rate},
          high{Biquad::Kind::HighPass, kHighCrossover, sample_rate},
          loudness{ebur128_init(2, sample_rate,
                                EBUR128_MODE_I | EBUR128_MODE_LRA | EBUR128_MODE_TRUE_PEAK)} {
        pending.reserve(window * 2);
        frame.resize(window);
        loudness_chunk.reserve(kLoudnessChunk * 2);
    }

    /// Takes one frame, both samples already made finite.
    void take(float left, float right) {
        const double mono = (static_cast<double>(left) + static_cast<double>(right)) / 2.0;
        ++frames;

        // The detection function, a window at a time.
        pending.push_back(mono);
        if (pending.size() == window) {
            next_window();
        }

        // The waveform's bands.
        const double low_band = low.process(mono);
        const double upper = rest.process(mono);
        const double mid_band = mid.process(upper);
        const double high_band = high.process(upper);
        peaks = {std::max(peaks[0], std::abs(low_band)), std::max(peaks[1], std::abs(mid_band)),
                 std::max(peaks[2], std::abs(high_band))};
        if (++in_point == frames_per_point) {
            end_point();
        }

        // Loudness, in chunks of a fixed size.
        loudness_chunk.push_back(left);
        loudness_chunk.push_back(right);
        if (loudness_chunk.size() == kLoudnessChunk * 2) {
            measure_chunk();
        }
    }

    /// Runs the detection function on the window that starts `pending`, and
    /// moves on by a step.
    void next_window() {
        std::ranges::copy(pending, frame.begin());
        const double value = detector->processTimeDomain(frame.data());
        detection.push_back(std::isfinite(value) ? value : 0.0);
        pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(step));
    }

    void end_point() {
        waveform.push_back(ipc::WaveformPoint{
            .low = byte_of(peaks[0]), .mid = byte_of(peaks[1]), .high = byte_of(peaks[2])});
        peaks = {};
        in_point = 0;
    }

    void measure_chunk() {
        if (loudness && !loudness_chunk.empty()) {
            static_cast<void>(ebur128_add_frames_float(loudness.get(), loudness_chunk.data(),
                                                       loudness_chunk.size() / 2));
        }
        loudness_chunk.clear();
    }

    /// The beats, trimmed to where there is music (requirement 5).
    std::vector<std::uint64_t> beats() {
        // The windows that run past the end, filled with zeros, until every
        // frame is in at least one.
        const std::uint64_t windows_needed = (frames + step - 1) / step;
        while (detection.size() < windows_needed) {
            pending.resize(window, 0.0);
            next_window();
        }
        if (detection.size() < kMinTrackedSteps) {
            return {};
        }
        const double largest = *std::ranges::max_element(detection);
        if (!(largest > 0.0)) {
            return {};
        }
        const double threshold = largest * kMusicThreshold;
        const auto first_music = static_cast<std::size_t>(std::distance(
            detection.begin(),
            std::ranges::find_if(detection, [&](double value) { return value >= threshold; })));
        const auto last_music =
            detection.size() - 1 -
            static_cast<std::size_t>(std::distance(
                detection.rbegin(),
                std::ranges::find_if(detection.rbegin(), detection.rend(),
                                     [&](double value) { return value >= threshold; })));
        const std::size_t from = first_music > kMusicMargin ? first_music - kMusicMargin : 0;
        const std::size_t to = last_music + kMusicMargin;

        TempoTrackV2 tracker{static_cast<float>(rate), static_cast<int>(step)};
        std::vector<double> beat_period(detection.size(), 0.0);
        std::vector<double> tempi;
        tracker.calculateBeatPeriod(detection, beat_period, tempi);
        std::vector<double> found;
        tracker.calculateBeats(detection, beat_period, found);

        std::vector<std::uint64_t> result;
        result.reserve(found.size());
        for (const double index : found) {
            if (!in_range(index, static_cast<double>(from), static_cast<double>(to))) {
                continue;
            }
            const auto beat = static_cast<std::uint64_t>(index) * step;
            // Whole frames, strictly increasing, each below the length.
            if (beat < frames && (result.empty() || beat > result.back())) {
                result.push_back(beat);
            }
        }
        return result;
    }

    Loudness measured() {
        measure_chunk();
        Loudness result;
        if (!loudness || frames == 0) {
            return result;
        }
        double integrated = 0.0;
        if (ebur128_loudness_global(loudness.get(), &integrated) == EBUR128_SUCCESS) {
            result.integrated =
                bounded(integrated, ipc::kMinIntegratedLoudness, ipc::kMaxIntegratedLoudness);
        }
        double range = 0.0;
        if (ebur128_loudness_range(loudness.get(), &range) == EBUR128_SUCCESS &&
            std::isfinite(range)) {
            result.range = std::clamp(range, 0.0, ipc::kMaxLoudnessRange);
        }
        double peak = 0.0;
        for (unsigned channel = 0; channel < 2; ++channel) {
            double channel_peak = 0.0;
            if (ebur128_true_peak(loudness.get(), channel, &channel_peak) == EBUR128_SUCCESS &&
                std::isfinite(channel_peak)) {
                peak = std::max(peak, channel_peak);
            }
        }
        if (peak > 0.0) {
            result.true_peak =
                bounded(20.0 * std::log10(peak), ipc::kMinTruePeak, ipc::kMaxTruePeak);
        }
        return result;
    }

    std::uint32_t rate;
    std::size_t step;
    std::size_t window;
    std::uint32_t frames_per_point;
    std::uint64_t frames = 0;

    std::unique_ptr<DetectionFunction> detector;
    /// The samples of the mono mix from the next window's start.
    std::vector<double> pending;
    /// The window handed to the detector.
    std::vector<double> frame;
    /// The detection function: one value a step.
    std::vector<double> detection;

    LinkwitzRiley low;
    LinkwitzRiley rest;
    LinkwitzRiley mid;
    LinkwitzRiley high;
    std::array<double, 3> peaks{};
    std::uint32_t in_point = 0;
    std::vector<ipc::WaveformPoint> waveform;

    std::unique_ptr<ebur128_state, Ebur128Destroy> loudness;
    std::vector<float> loudness_chunk;
};

Analyzer::Analyzer(std::uint32_t rate) : state_{std::make_unique<State>(rate)} {}

Analyzer::Analyzer(Analyzer&&) noexcept = default;
Analyzer& Analyzer::operator=(Analyzer&&) noexcept = default;
Analyzer::~Analyzer() = default;

void Analyzer::add(std::span<const float> samples) {
    State& state = *state_;
    for (std::size_t i = 0; i + 1 < samples.size(); i += 2) {
        // Requirement 4: NaN and infinities count as 0.
        const float left = std::isfinite(samples[i]) ? samples[i] : 0.0F;
        const float right = std::isfinite(samples[i + 1]) ? samples[i + 1] : 0.0F;
        state.take(left, right);
    }
}

Analysis Analyzer::finish() {
    State& state = *state_;
    if (state.in_point > 0) {
        state.end_point();
    }
    Analysis result;
    result.frames = state.frames;
    result.beats = state.beats();
    result.grid = fit_grid(result.beats, state.rate, state.frames);
    result.loudness = state.measured();
    result.waveform =
        Waveform{.frames_per_point = state.frames_per_point, .points = std::move(state.waveform)};
    return result;
}

} // namespace ks::analysis
