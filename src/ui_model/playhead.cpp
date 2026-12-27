// SPDX-License-Identifier: GPL-3.0-or-later

#include <ks/ui_model/playhead.h>

#include <ks/client/snapshot.h>
#include <ks/ipc/state.h>
#include <ks/ipc/track_segment.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <optional>

namespace ks::ui_model {

namespace {

using Seconds = std::chrono::duration<double>;

/// Frames further apart than this aren't successive.
constexpr Seconds kLongGap{1.0};

/// `later` - `earlier`, in seconds: in reals, so that no two times overflow.
double seconds_between(HostClock::time_point earlier, HostClock::time_point later) noexcept {
    const auto seconds = [](HostClock::time_point time) {
        return Seconds{time.time_since_epoch()}.count();
    };
    // Times that are close, the usual ones, keep every nanosecond.
    if (std::abs(seconds(later) - seconds(earlier)) < 1e6) {
        return Seconds{later - earlier}.count();
    }
    return seconds(later) - seconds(earlier);
}

/// How much of a distance is closed in `seconds`.
double closing(double seconds) noexcept {
    return 1.0 - std::exp(-seconds / Seconds{kSmoothing}.count());
}

/// Whether the engine could have published these.
bool possible(const client::DeckInfo& deck) noexcept {
    return deck.loaded && std::isfinite(deck.position) &&
           std::abs(deck.rate) <= ipc::kMaxDeckRate &&
           deck.track_sample_rate >= ipc::kMinTrackRate &&
           deck.track_sample_rate <= ipc::kMaxTrackRate;
}

/// Track frames in a second of playing.
double speed(const client::DeckInfo& deck) noexcept {
    return deck.rate * static_cast<double>(deck.track_sample_rate);
}

} // namespace

std::optional<Audible> audible(const client::DeckInfo& deck, HostClock::time_point shown) noexcept {
    if (!possible(deck)) {
        return std::nullopt;
    }
    if (!deck.playing || deck.waiting) {
        return Audible{.position = deck.position, .limited = false};
    }
    constexpr double kMost = Seconds{kMaxAhead}.count();
    const double ahead_s =
        seconds_between(deck.host_time, shown) - Seconds{deck.output_latency}.count();
    const double moved_s = std::clamp(ahead_s, -kMost, kMost);
    const double wanted = deck.position + (speed(deck) * moved_s);
    const double position = std::clamp(wanted, 0.0, static_cast<double>(deck.frames_ready));
    return Audible{.position = position, .limited = moved_s != ahead_s || position != wanted};
}

std::optional<double> Playhead::advance(const client::DeckInfo& deck,
                                        HostClock::time_point shown) noexcept {
    const std::optional<Audible> target = audible(deck, shown);
    if (!target) {
        last_.reset();
        return std::nullopt;
    }
    const bool playing = deck.playing && !deck.waiting;
    const double elapsed_s = last_ ? seconds_between(last_->shown, shown) : 0.0;
    double position = target->position;
    bool starting = false;
    if (playing && last_ && last_->track_id == deck.track_id && elapsed_s >= 0.0 &&
        elapsed_s <= kLongGap.count()) {
        // How far the sound is ahead of what was drawn, the way it plays.
        const double direction = speed(deck) < 0.0 ? -1.0 : 1.0;
        const double ahead = (target->position - last_->position) * direction;
        const double furthest = Seconds{kMaxAhead}.count() * std::abs(speed(deck));
        starting = (last_->starting || !last_->playing) && ahead < 0.0 && -ahead <= furthest;
        if (starting) {
            position = last_->position;
        } else {
            const double expected = last_->position + (speed(deck) * elapsed_s);
            const double distance = target->position - expected;
            const double jump =
                Seconds{kJump}.count() * static_cast<double>(deck.track_sample_rate);
            if (target->limited) {
                // It ends there, and isn't overshot on the way.
                const bool beyond = (expected - target->position) * direction >= 0.0;
                position = beyond || std::abs(distance) > jump ? target->position : expected;
            } else if (std::abs(distance) <= jump) {
                position = expected + (distance * closing(elapsed_s));
            }
        }
    }
    last_ = Last{.track_id = deck.track_id,
                 .shown = shown,
                 .position = position,
                 .starting = starting,
                 .playing = playing};
    return position;
}

HostClock::time_point FrameClock::next(HostClock::time_point drawn,
                                       std::chrono::nanoseconds interval,
                                       std::chrono::nanoseconds delay) noexcept {
    const HostClock::time_point estimate = drawn + delay;
    HostClock::time_point shown = estimate;
    if (interval.count() > 0 && last_ && estimate > *last_ && estimate - *last_ < kLongGap) {
        const double interval_s = Seconds{interval}.count();
        const double refreshes =
            std::max(1.0, std::round(Seconds{estimate - *last_}.count() / interval_s));
        const double elapsed_s = refreshes * interval_s;
        const HostClock::time_point expected =
            *last_ + std::chrono::duration_cast<HostClock::duration>(Seconds{elapsed_s});
        shown = expected + std::chrono::duration_cast<HostClock::duration>(
                               Seconds{estimate - expected} * closing(elapsed_s));
    }
    last_ = shown;
    return shown;
}

} // namespace ks::ui_model
