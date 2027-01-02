// SPDX-License-Identifier: GPL-3.0-or-later
#include <ks/engine/safety.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace ks::engine {

namespace {

/// The limiter's gain becomes 1 once it's releasing to 1 and this close.
constexpr double kReleaseSnap = 1e-4;

/// A meter's level falls by 20 dB in this long: 10^(−1 / (this × sample rate))
/// in each frame.
constexpr double kLevelFallSeconds = 1.7;

/// A level below this, −120 dB, is 0.
constexpr double kLowestLevel = 1e-6;

/// Longer fades are treated as this long, so frame counts can't overflow.
constexpr std::chrono::milliseconds kMaxFade = std::chrono::hours{24};

/// The ceiling as a gain. Above 0 dBFS, or NaN, is treated as 0 dBFS.
float ceiling_gain(double dbfs) noexcept {
    if (!(dbfs < 0.0)) {
        return 1.0F;
    }
    return static_cast<float>(std::pow(10.0, dbfs / 20.0));
}

/// `duration` in frames at `sample_rate`, rounded to the nearest frame. A
/// negative duration is 0.
std::uint64_t to_frames(std::chrono::milliseconds duration,
                        std::uint32_t sample_rate) noexcept KS_NONBLOCKING {
    const auto ms = static_cast<std::uint64_t>(
        std::clamp(duration, std::chrono::milliseconds{0}, kMaxFade).count());
    return ((ms * sample_rate) + 500) / 1000;
}

/// 1 − e^(−1 / (release × sample_rate)): 1, an instant release, if release
/// isn't positive.
double release_step(std::chrono::milliseconds release,
                    std::uint32_t sample_rate) noexcept KS_NONBLOCKING {
    if (release <= std::chrono::milliseconds{0} || sample_rate == 0) {
        return 1.0;
    }
    const double frames =
        std::chrono::duration<double>(release).count() * static_cast<double>(sample_rate);
    return -std::expm1(-1.0 / frames);
}

} // namespace

SafetyStage::SafetyStage(const SafetyConfig& config) noexcept
    : config_{config}, ceiling_{ceiling_gain(config.ceiling_dbfs)} {}

void SafetyStage::set_sample_rate(std::uint32_t sample_rate) noexcept KS_NONBLOCKING {
    sample_rate_ = sample_rate;
    fade_frames_ = to_frames(config_.fade, sample_rate);
    release_step_ = release_step(config_.release, sample_rate);
    level_fall_ = std::pow(10.0, -1.0 / (kLevelFallSeconds * static_cast<double>(sample_rate)));
    fade_position_ = std::min(fade_position_, fade_frames_);
}

void SafetyStage::process(const Block& block, bool muted) noexcept KS_NONBLOCKING {
    if (block.sample_rate != sample_rate_) {
        set_sample_rate(block.sample_rate);
    }
    if (block.resumed) {
        fade_position_ = 0;
    }
    muted_ = muted;
    const std::uint64_t target = muted ? 0 : fade_frames_;
    // A channel that the block doesn't have has no level.
    std::ranges::fill(std::span{meters_.levels}.subspan(block.channels.size()), 0.0);

    for (std::size_t i = 0; i < block.frames; ++i) {
        // 1. NaN and Inf become 0, and silence the frame.
        const bool non_finite = zero_non_finite(block, i);
        if (non_finite) {
            fade_position_ = 0;
        }
        // 2 to 4, for each stereo pair: the fade gain, the pair's limiter
        // gain, and the clamp.
        const float fade = fade_gain(muted, non_finite);
        bool limited = false;
        for (std::size_t first = 0; first < block.channels.size(); first += 2) {
            const std::span<const std::span<float>> pair = block.channels.subspan(
                first, std::min<std::size_t>(2, block.channels.size() - first));
            const float peak = scale(pair, i, fade);
            for (std::size_t c = 0; c < pair.size(); ++c) {
                measure(first + c, pair[c][i]);
            }
            const float limiter_gain = limit(first / 2, peak);
            if (limiter_gain < 1.0F) {
                limited = true;
                ++std::span{meters_.limited_frames}[first / 2];
            }
            for (const std::span<float> channel : pair) {
                float& sample = channel[i];
                sample = std::clamp(sample * limiter_gain, -ceiling_, ceiling_);
            }
        }
        if (limited) {
            ++limited_frames_;
        }
        // 5. The fade takes one step toward its target.
        if (fade_position_ < target) {
            ++fade_position_;
        } else if (fade_position_ > target) {
            --fade_position_;
        }
    }
}

bool SafetyStage::zero_non_finite(const Block& block, std::size_t frame) noexcept KS_NONBLOCKING {
    bool found = false;
    for (const std::span<float> channel : block.channels) {
        float& sample = channel[frame];
        if (!std::isfinite(sample)) {
            sample = 0.0F;
            ++non_finite_samples_;
            found = true;
        }
    }
    return found;
}

float SafetyStage::fade_gain(bool muted, bool non_finite) const noexcept KS_NONBLOCKING {
    if (fade_frames_ != 0) {
        return static_cast<float>(fade_position_) / static_cast<float>(fade_frames_);
    }
    return muted || non_finite ? 0.0F : 1.0F;
}

float SafetyStage::scale(std::span<const std::span<float>> channels, std::size_t frame,
                         float gain) noexcept KS_NONBLOCKING {
    float peak = 0.0F;
    for (const std::span<float> channel : channels) {
        float& sample = channel[frame];
        sample *= gain;
        peak = std::max(peak, std::abs(sample));
    }
    return peak;
}

void SafetyStage::measure(std::size_t channel, float sample) noexcept KS_NONBLOCKING {
    double& level = std::span{meters_.levels}[channel];
    const double fallen = level * level_fall_;
    level = std::max(fallen < kLowestLevel ? 0.0 : fallen, std::abs(static_cast<double>(sample)));
}

float SafetyStage::limit(std::size_t group, float peak) noexcept KS_NONBLOCKING {
    double& gain = std::span{limiter_gains_}[group];
    const double target =
        peak > ceiling_ ? static_cast<double>(ceiling_) / static_cast<double>(peak) : 1.0;
    if (target < gain) {
        gain = target; // instant attack
    } else {
        gain += (target - gain) * release_step_;
        // Only when releasing to 1: snapping to 1 while the target is below
        // it would flip between the two on every frame.
        if (target == 1.0 && 1.0 - gain <= kReleaseSnap) {
            gain = 1.0;
        }
    }
    return static_cast<float>(gain);
}

bool SafetyStage::silenced() const noexcept KS_NONBLOCKING {
    return muted_ && fade_position_ == 0;
}

std::uint64_t SafetyStage::non_finite_samples() const noexcept KS_NONBLOCKING {
    return non_finite_samples_;
}

std::uint64_t SafetyStage::limited_frames() const noexcept KS_NONBLOCKING {
    return limited_frames_;
}

const Meters& SafetyStage::meters() const noexcept KS_NONBLOCKING {
    return meters_;
}

const SafetyConfig& SafetyStage::config() const noexcept KS_NONBLOCKING {
    return config_;
}

} // namespace ks::engine
